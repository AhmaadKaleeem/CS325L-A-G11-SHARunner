#include "runner/execute.hpp"
#include "runner/fd.hpp"
#include "runner/resource_monitor.hpp"
#include "runner/signals.hpp"

#include <dirent.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <mutex>
#include <set>
#include <string_view>

using namespace std;

namespace {

// The kernel counts CPU ticks for its limit. The measured time can be some ms lower.
// The kernel limit stays this much above tl_ms, so that the measured time decides TLE.
constexpr long kCpuTickToleranceMs = 20;

// RLIMIT_AS counts virtual memory, which is larger than the resident memory that we judge.
constexpr rlim_t kAddressSpaceHeadroomKb = 256 * 1024;

// RLIMIT_NPROC counts all tasks (processes and threads) of the user, not of one program.
// shortcut: fixed ceiling; if the user can have more tasks, count them and add headroom.
constexpr rlim_t kMaxUserTasks = 4096;
constexpr size_t kMaxOutputBytes = 8 * 1024 * 1024;
constexpr int kChildCheckMs = 50;
constexpr chrono::milliseconds kMonitorDeadlineFallback{50};
constexpr chrono::milliseconds kTerminationGrace{500};
using Clock = chrono::steady_clock;

bool make_pipe(Fd& reader, Fd& writer) {
    int ends[2];
    if (pipe2(ends, O_CLOEXEC) != 0) return false;
    reader.reset(ends[0]);
    writer.reset(ends[1]);
    for (Fd* end : {&reader, &writer}) {
        if (end->get() >= 3) continue;
        const int moved = fcntl(end->get(), F_DUPFD_CLOEXEC, 3);
        if (moved < 0) return false;
        end->reset(moved);
    }
    return true;
}

bool nonblocking(int fd) {
    const int flags = fcntl(fd, F_GETFL);
    return flags >= 0 && fcntl(fd, F_SETFL, flags | O_NONBLOCK) == 0;
}

ssize_t read_bytes(int fd, void* buffer, size_t size) {
    ssize_t count;
    do count = read(fd, buffer, size);
    while (count < 0 && errno == EINTR);
    return count;
}

ssize_t write_bytes(int fd, const void* buffer, size_t size) {
    ssize_t count;
    do count = write(fd, buffer, size);
    while (count < 0 && errno == EINTR);
    return count;
}

int open_stream(int dir, const string& path, int flags) {
    if (path.empty() || path == "/dev/null") return open("/dev/null", (flags & O_ACCMODE) | O_CLOEXEC);
    Fd file(openat(dir, path.c_str(), flags | O_NONBLOCK | O_CLOEXEC, 0600));
    struct stat info{};
    if (file.get() < 0 || fstat(file.get(), &info) != 0 || !S_ISREG(info.st_mode)) return -1;
    return fcntl(file.get(), F_DUPFD_CLOEXEC, 3);
}

struct Proc {
    pid_t pid;
    pid_t ppid;
    pid_t pgrp;
    char state;
};

vector<Proc> list_processes() {
    vector<Proc> processes;
    DIR* proc = opendir("/proc");
    if (!proc) return processes;
    while (const dirent* entry = readdir(proc)) {
        char* end = nullptr;
        const long pid = strtol(entry->d_name, &end, 10);
        if (*end != '\0' || pid <= 0) continue;
        const string path = string("/proc/") + entry->d_name + "/stat";
        FILE* file = fopen(path.c_str(), "re");
        if (!file) continue;
        char line[1024];
        const bool read_line = fgets(line, sizeof line, file) != nullptr;
        fclose(file);
        // The command name can hold spaces and brackets, so parse after the last bracket.
        const char* fields = read_line ? strrchr(line, ')') : nullptr;
        Proc process{static_cast<pid_t>(pid), 0, 0, '?'};
        if (fields && sscanf(fields + 1, " %c %d %d", &process.state, &process.ppid, &process.pgrp) == 3)
            processes.push_back(process);
    }
    closedir(proc);
    return processes;
}

// Direct children that are still running. Cleanup of one program must not touch the others.
mutex live_mutex;
set<pid_t> live_children;

struct LiveChild {
    explicit LiveChild(pid_t pid) : pid_(pid) {
        lock_guard lock(live_mutex);
        live_children.insert(pid_);
    }
    ~LiveChild() {
        lock_guard lock(live_mutex);
        live_children.erase(pid_);
    }
    pid_t pid_;
};

struct Cleanup {
    bool clean = true;
    int reaped = 0;     // adopted descendants reaped here
    int remaining = 0;  // descendants still alive at the end
};

// Descendants of a program: members of its group, and orphans that the Runner adopted as a
// subreaper. The second kind includes processes that left the group with setsid().
// Zombie orphans are reaped here. Zombies of other parents leave with their parent.
vector<pid_t> sweep(pid_t group, int& reaped) {
    vector<pid_t> alive;
    const pid_t self = getpid();
    const auto processes = list_processes();
    lock_guard lock(live_mutex);
    for (const Proc& process : processes) {
        if (process.pid == self || live_children.count(process.pid) ||
            (process.pgrp != group && process.ppid != self)) continue;
        if (process.state != 'Z') alive.push_back(process.pid);
        else if (process.ppid == self && waitpid(process.pid, nullptr, WNOHANG) == process.pid) ++reaped;
    }
    return alive;
}

void signal_all(const vector<pid_t>& pids, int signal_number) {
    for (const pid_t pid : pids) kill(pid, signal_number);
}

// SIGTERM, a grace period, then SIGKILL, until no descendant is alive.
Cleanup cleanup_group(pid_t group) {
    Cleanup cleanup;
    auto alive = sweep(group, cleanup.reaped);
    for (const int signal_number : {SIGTERM, SIGKILL}) {
        if (alive.empty()) break;
        signal_all(alive, signal_number);
        const auto stop = Clock::now() + kTerminationGrace;
        while (!alive.empty() && Clock::now() < stop) {
            usleep(5000);
            alive = sweep(group, cleanup.reaped);
            if (signal_number == SIGKILL) signal_all(alive, SIGKILL);
        }
    }
    cleanup.remaining = static_cast<int>(alive.size());
    cleanup.clean = alive.empty();
    return cleanup;
}

struct Child {
    pid_t pid;
    Clock::time_point deadline;
    RunnerSignals* signals;
    ResourceMonitor* monitor;
    int status = 0;
    rusage usage{};
    bool reaped = false;
    bool timed_out = false;
    bool terminating = false;
    bool group_done = false;
    Cleanup cleanup{};
    int extra_reaped = 0;
    bool cancel_seen = false;
    bool memory_hit = false;
    const bool* cancel = nullptr;
    int control_fd = -1;
    const RunSpec* spec = nullptr;

    bool collect(int options) {
        if (signals) {
            vector<ChildExit> exits;
            if (!signals->reap(exits, options == 0)) return false;
            for (const auto& exit : exits) {
                if (exit.pid != pid) {
                    ++extra_reaped;
                    continue;
                }
                status = exit.status;
                usage = exit.usage;
                reaped = true;
            }
            return true;
        }
        pid_t result;
        do result = wait4(pid, &status, options, &usage);
        while (result < 0 && errno == EINTR);
        reaped = result == pid;
        return result >= 0;
    }

    bool check_deadline() {
        if (reaped) return true;
        const auto now = Clock::now();
        const bool stopping = signals && signals->stopping();
        const bool cancelled = !terminating && cancel && *cancel;
        const bool expired = !terminating && ((monitor && monitor->expired()) ||
                             (spec->external_time && *spec->external_time));
        const bool over_memory = !terminating && ((monitor && monitor->over_memory()) ||
                                 (spec->external_memory && *spec->external_memory));
        if (now < deadline && !expired && !over_memory && !cancelled && (!stopping || terminating))
            return true;

        if (killpg(pid, terminating ? SIGKILL : SIGTERM) < 0 && errno != ESRCH) return false;
        if (!terminating && !stopping) {
            if (cancelled) {
                cancel_seen = true;
                if (spec->on_cleanup) spec->on_cleanup("TERMINATING", 0, 0);
            } else if (over_memory) {
                memory_hit = true;
                if (spec->on_limit) spec->on_limit("MLE");
            } else {
                timed_out = true;
                if (spec->on_limit) spec->on_limit("TLE");
            }
        }
        deadline = terminating ? Clock::time_point::max() : now + kTerminationGrace;
        terminating = true;
        return true;
    }

    int poll_timeout_ms() const {
        if (reaped) return 0;
        if (deadline == Clock::time_point::max()) return signals ? -1 : kChildCheckMs;
        const auto left = chrono::ceil<chrono::milliseconds>(deadline - Clock::now());
        const int max_wait_ms = signals ? numeric_limits<int>::max() : kChildCheckMs;
        return static_cast<int>(clamp<long long>(left.count(), 0, max_wait_ms));
    }
};

bool transfer(Child& child, int input, int output, Fd& to_child, Fd& from_child) {
    char in_buffer[8192], out_buffer[8192];
    size_t in_offset = 0, in_size = 0, total_output = 0;

    for (;;) {
        if (!child.reaped && !child.collect(WNOHANG)) return false;
        if (child.reaped && !child.group_done) {
            child.group_done = true;
            child.cleanup = cleanup_group(child.pid);
            child.cleanup.reaped += 1 + child.extra_reaped;
            if (child.cancel_seen && child.spec->on_cleanup)
                child.spec->on_cleanup(child.cleanup.clean ? "CLEANED" : "FAILED", child.cleanup.reaped,
                                       child.cleanup.remaining);
        }
        // A descendant can hold stdout open. Drain buffered bytes after the direct child exits.
        if (child.reaped) to_child.reset();
        if (child.reaped && from_child.get() < 0) return true;

        if (!child.check_deadline()) return false;
        const int wake_fd = !child.reaped && child.signals ? child.signals->fd() : -1;
        const int monitor_fd = !child.reaped && child.monitor ? child.monitor->fd() : -1;
        const int control_fd = child.reaped ? -1 : child.control_fd;
        pollfd pipes[]{{from_child.get(), POLLIN, 0}, {to_child.get(), POLLOUT, 0},
                       {wake_fd, POLLIN, 0}, {monitor_fd, POLLIN, 0}, {control_fd, POLLIN, 0}};
        const int ready = poll(pipes, 5, child.poll_timeout_ms());
        if (ready < 0 && errno == EINTR) continue;
        if (ready < 0 || (pipes[0].revents & (POLLERR | POLLNVAL)) ||
            (pipes[1].revents & (POLLERR | POLLHUP | POLLNVAL)) ||
            ((pipes[2].revents | pipes[3].revents) & (POLLERR | POLLHUP | POLLNVAL))) return false;
        if ((pipes[3].revents & POLLIN) && !child.monitor->drain()) return false;
        // A closed control channel only ends control. The program keeps running.
        if ((pipes[4].revents & (POLLIN | POLLHUP | POLLERR | POLLNVAL)) &&
            (!child.spec->on_control || !child.spec->on_control()))
            child.control_fd = -1;
        if (ready == 0 && child.reaped) return true;

        if (pipes[0].revents & (POLLIN | POLLHUP)) {
            const ssize_t count = read_bytes(from_child.get(), out_buffer, sizeof out_buffer);
            if (count == 0) from_child.reset();
            else if (count < 0) {
                if (errno != EAGAIN) return false;
            } else {
                total_output += count;
                if (total_output > kMaxOutputBytes) return false;
                for (ssize_t offset = 0; offset < count;) {
                    const ssize_t written = write_bytes(output, out_buffer + offset, count - offset);
                    if (written <= 0) return false;
                    offset += written;
                }
            }
        }

        if (pipes[1].revents & POLLOUT) {
            if (in_offset == in_size) {
                const ssize_t count = read_bytes(input, in_buffer, sizeof in_buffer);
                if (count < 0) return false;
                if (count == 0) {
                    to_child.reset();
                    continue;
                }
                in_size = count;
                in_offset = 0;
            }
            const ssize_t count = write_bytes(to_child.get(), in_buffer + in_offset, in_size - in_offset);
            if (count > 0) in_offset += count;
            else if (count < 0 && errno != EAGAIN) return false;
        }
    }
}

// Child only. Async-signal-safe calls only.
bool redirect(const char* path, int flags, int target_fd) {
    int fd = open(path, flags, 0600);
    return fd >= 0 && dup2(fd, target_fd) >= 0;
}

const char* or_null(const string& path) {
    return path.empty() ? "/dev/null" : path.c_str();
}

vector<string> executable_paths(const string& program) {
    if (program.find('/') != string::npos || program.empty()) return {program};
    const char* path = getenv("PATH");
    string_view search = path ? path : "/bin:/usr/bin";
    vector<string> candidates;
    for (;;) {
        const size_t colon = search.find(':');
        const auto dir = search.substr(0, colon);
        candidates.push_back(dir.empty() ? program : string(dir) + "/" + program);
        if (colon == search.npos) return candidates;
        search.remove_prefix(colon + 1);
    }
}

// Child only. Search paths and argument storage come from the dispatcher.
void exec_candidates(const char* const* paths, char* const* argv) {
    bool denied = false;
    for (; *paths; ++paths) {
        execv(*paths, argv);
        if (errno == EACCES) denied = true;
        else if (errno != ENOENT && errno != ENOTDIR) return;
    }
    errno = denied ? EACCES : ENOENT;
}

// An inherited lower hard limit wins, because a process cannot raise it.
bool prepare_limit(int resource, rlim_t soft, rlim_t hard, rlimit& wanted) {
    rlimit current{};
    if (getrlimit(resource, &current) != 0) return false;
    wanted = {min(soft, current.rlim_max), min(hard, current.rlim_max)};
    return true;
}

}  // namespace

RunResult execute(const RunSpec& spec, RunnerSignals* signals, ResourceMonitor* monitor) {
    const RunResult failed{"IE", 0, 0};
    if (spec.argv.empty() || (signals && signals->stopping())) return failed;

    // Prepare all child data here. The child must not allocate memory.
    vector<char*> argv;
    for (const string& arg : spec.argv) argv.push_back(const_cast<char*>(arg.c_str()));
    argv.push_back(nullptr);
    char* const* child_argv = argv.data();
    const auto candidates = monitor ? executable_paths(spec.argv.front()) : vector<string>{};
    vector<const char*> paths;
    for (const auto& candidate : candidates) paths.push_back(candidate.c_str());
    paths.push_back(nullptr);
    const char* const* child_paths = paths.data();
    const char* dir = spec.dir.empty() ? nullptr : spec.dir.c_str();
    const char* err = or_null(spec.err_path);
    const int write_flags = O_WRONLY | O_CREAT | O_TRUNC;

    Fd workdir(dir ? open(dir, O_DIRECTORY | O_CLOEXEC) : -1);
    if (dir && workdir.get() < 0) return failed;
    const int dir_fd = dir ? workdir.get() : AT_FDCWD;
    Fd in_file(spec.input_fd < 0 ? open_stream(dir_fd, spec.in_path, O_RDONLY) : -1);
    const int input = spec.input_fd < 0 ? in_file.get() : spec.input_fd;
    if (input < 0) return failed;
    Fd out_file(spec.output_fd < 0 ? open_stream(dir_fd, spec.out_path, write_flags) : -1);
    const int output = spec.output_fd < 0 ? out_file.get() : spec.output_fd;
    if (output < 0) return failed;

    const rlim_t cpu_s = (spec.tl_ms + kCpuTickToleranceMs) / 1000 + 1;  // whole seconds

    const rlim_t as_bytes = (static_cast<rlim_t>(spec.ml_kb) + kAddressSpaceHeadroomKb) * 1024;
    rlimit cpu_limit{}, address_limit{}, task_limit{};
    if (!prepare_limit(RLIMIT_CPU, cpu_s, cpu_s + 1, cpu_limit) ||
        !prepare_limit(RLIMIT_AS, as_bytes, as_bytes, address_limit) ||
        (!spec.skip_task_limit && !prepare_limit(RLIMIT_NPROC, kMaxUserTasks, kMaxUserTasks, task_limit)))
        return failed;

    Fd child_input, to_child, from_child, child_output, error_read, error_write;
    if (!make_pipe(child_input, to_child) || !make_pipe(from_child, child_output) ||
        !make_pipe(error_read, error_write) || !nonblocking(to_child.get()) ||
        !nonblocking(from_child.get())) return failed;

    const auto deadline = spec.enforce_wall_limit ? Clock::now() + chrono::milliseconds(spec.tl_ms)
                                                 : Clock::time_point::max();
    struct sigaction child_interrupt{};
    child_interrupt.sa_handler = SIG_DFL;
    sigemptyset(&child_interrupt.sa_mask);
    const pid_t supervisor = getpid();
    pid_t pid = fork();
    if (pid == 0) {
        if ((!spec.stop_with_supervisor ||
             (prctl(PR_SET_PDEATHSIG, SIGKILL, 0, 0, 0) == 0 && getppid() == supervisor)) &&
            setpgid(0, 0) == 0 && (!signals || sigaction(SIGINT, &child_interrupt, nullptr) == 0) &&
            (!dir || fchdir(dir_fd) == 0) && dup2(child_input.get(), 0) >= 0 &&
            dup2(child_output.get(), 1) >= 0 && redirect(err, write_flags, 2) &&
            close_range(3, ~0U, CLOSE_RANGE_CLOEXEC) == 0 &&
            // SIGXCPU at the soft limit, SIGKILL at the hard limit.
            setrlimit(RLIMIT_CPU, &cpu_limit) == 0 && setrlimit(RLIMIT_AS, &address_limit) == 0 &&
            (spec.skip_task_limit || setrlimit(RLIMIT_NPROC, &task_limit) == 0)) {
            if (monitor) exec_candidates(child_paths, child_argv);
            else execvp(child_argv[0], child_argv);
        }
        int child_errno = errno;
        (void)!write_bytes(error_write.get(), &child_errno, sizeof child_errno);
        _exit(127);
    }

    if (pid < 0) return failed;
    const LiveChild live_child(pid);
    // Keep the stdin read end until transfer ends, so writes cannot raise SIGPIPE.
    child_output.reset();
    error_write.reset();
    // The parent must confirm the group before any group signal is allowed.
    if (setpgid(pid, pid) != 0 && getpgid(pid) != pid) {
        (void)!kill(pid, SIGKILL);
        Child child{pid, deadline, signals, monitor};
        return child.collect(0) && child.reaped ? failed : RunResult{"IE", 0, 0, false};
    }
    if (spec.on_started) spec.on_started(pid);
    if (monitor) monitor->watch(pid, deadline, spec.ml_kb);
    const auto fallback = monitor && spec.enforce_wall_limit ? deadline + kMonitorDeadlineFallback : deadline;
    Child child{pid, fallback, signals, monitor};
    child.cancel = spec.cancel;
    child.control_fd = spec.control_fd;
    child.spec = &spec;
    const bool transferred = transfer(child, input, output, to_child, from_child);
    const long sampled_peak_kb = monitor ? monitor->peak_kb() : 0;
    const bool monitor_expired = monitor && monitor->expired();
    if (monitor) monitor->unwatch();
    if (!transferred) {
        if (!child.reaped && (killpg(pid, SIGKILL) == 0 || errno == ESRCH)) child.collect(0);
        const Cleanup cleanup = child.group_done ? child.cleanup : child.reaped ? cleanup_group(pid)
                                                                                 : Cleanup{false, 0, 1};
        return {"IE", 0, 0, cleanup.clean, child.cancel_seen, cleanup.reaped, cleanup.remaining};
    }
    int child_errno = 0;
    if (read_bytes(error_read.get(), &child_errno, sizeof child_errno) != 0 || out_file.reset() != 0)
        return {"IE", 0, 0, child.cleanup.clean, child.cancel_seen, child.cleanup.reaped, child.cleanup.remaining};
    if (signals && signals->stopping())
        return {"IE", 0, 0, child.cleanup.clean, child.cancel_seen, child.cleanup.reaped, child.cleanup.remaining};
    const auto& usage = child.usage;
    const int status = child.status;

    // Add before the division, so that truncation does not lose 1 ms.
    long long cpu_us = (usage.ru_utime.tv_sec + usage.ru_stime.tv_sec) * 1000000LL +
                       usage.ru_utime.tv_usec + usage.ru_stime.tv_usec;
    RunResult result{"", static_cast<long>(cpu_us / 1000), max(usage.ru_maxrss, sampled_peak_kb),
                     child.cleanup.clean, child.cancel_seen, child.cleanup.reaped, child.cleanup.remaining};
    const bool cpu_limit_signal = WIFSIGNALED(status) && WTERMSIG(status) == SIGXCPU &&
                                  result.cpu_ms + kCpuTickToleranceMs >= spec.tl_ms;
    if (child.timed_out || monitor_expired || cpu_limit_signal || result.cpu_ms > spec.tl_ms)
        result.exit = "TLE";
    else if (child.memory_hit || result.peak_kb > spec.ml_kb)
        result.exit = "MLE";
    else if (WIFSIGNALED(status))
        result.exit = "SIG:" + to_string(WTERMSIG(status));
    else
        result.exit = "EXIT:" + to_string(WEXITSTATUS(status));
    return result;
}

bool clean_adopted_children() {
    // No live helper owns any child at this point. Select only adopted children.
    return cleanup_group(-1).clean;
}
