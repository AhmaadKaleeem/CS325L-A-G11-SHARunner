#include "runner/execute.hpp"
#include "runner/jail_init.hpp"
#include "runner/fd.hpp"
#include "runner/jail.hpp"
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
// A program or compiler can write one file this large. A write past it raises SIGXFSZ.
// Judged output is a pipe, so it is not a file and the 8 MiB cap above still decides OLE.
constexpr rlim_t kMaxFileBytes = 16 * 1024 * 1024;
// A program gets no core file.
constexpr rlim_t kMaxCoreBytes = 0;
// The error stream of the compiler goes to a file. The file keeps this many bytes.
constexpr size_t kMaxErrorBytes = 64 * 1024;
// The fallback for close_range() marks at most this many descriptors.
constexpr int kMaxScannedDescriptors = 1 << 16;
// The program does not inherit the environment of the Runner. It gets these variables only.
constexpr const char* kChildPath = "/usr/local/bin:/usr/bin:/bin";
constexpr const char* kChildLanguage = "C.UTF-8";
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

// Processes in the same PID namespace as the leader, without the leader. Used in a jail.
int count_jail_members(pid_t leader) {
    char link[64], target[64], other[64];
    snprintf(link, sizeof link, "/proc/%d/ns/pid", static_cast<int>(leader));
    const ssize_t length = readlink(link, target, sizeof target - 1);
    if (length <= 0) return 0;
    int members = 0;
    for (const Proc& process : list_processes()) {
        if (process.pid == leader || process.state == 'Z') continue;
        snprintf(link, sizeof link, "/proc/%d/ns/pid", static_cast<int>(process.pid));
        const ssize_t other_length = readlink(link, other, sizeof other - 1);
        if (other_length == length && memcmp(other, target, length) == 0) ++members;
    }
    return members;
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
    int jail_members = 0;  // descendants that the kernel removed with the jail
    bool cancel_seen = false;
    bool output_limit_hit = false;  // the program wrote more than kMaxOutputBytes
    bool memory_hit = false;
    const bool* cancel = nullptr;
    int control_fd = -1;
    const RunSpec* spec = nullptr;
    Clock::time_point next_cpu_check{};

    // Without a monitor, this supervisor measures CPU time itself, every kChildCheckMs.
    bool cpu_limit_reached() {
        if (!spec || !spec->enforce_wall_limit || monitor || spec->external_time || reaped) return false;
        const auto now = Clock::now();
        if (now < next_cpu_check) return false;
        next_cpu_check = now + chrono::milliseconds(kChildCheckMs);
        Fd process(open(("/proc/" + to_string(pid)).c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC));
        if (process.get() < 0) return false;
        const long cpu_ms = read_tree_use(process.get()).cpu_ticks * 1000 / sysconf(_SC_CLK_TCK);
        return cpu_ms >= spec->tl_ms;
    }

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
                             (spec->external_time && *spec->external_time) || cpu_limit_reached());
        const bool over_memory = !terminating && ((monitor && monitor->over_memory()) ||
                                 (spec->external_memory && *spec->external_memory));
        if (now < deadline && !expired && !over_memory && !cancelled && (!stopping || terminating))
            return true;

        // The count is for the cancel report only. A scan costs seconds while a fork bomb runs.
        if (spec->jailed && !terminating && cancelled) jail_members = count_jail_members(pid);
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
        if (deadline == Clock::time_point::max()) return signals && !(spec && spec->enforce_wall_limit && !monitor) ? -1 : kChildCheckMs;
        const auto left = chrono::ceil<chrono::milliseconds>(deadline - Clock::now());
        // Without a monitor, wake often enough to measure CPU time.
        const bool measures_cpu = spec && spec->enforce_wall_limit && !monitor && !spec->external_time;
        const int max_wait_ms = signals && !measures_cpu ? numeric_limits<int>::max() : kChildCheckMs;
        return static_cast<int>(clamp<long long>(left.count(), 0, max_wait_ms));
    }
};

// err_from: the error stream of the program, if the caller wants it kept in a file (err_output).
// The file gets at most kMaxErrorBytes. The rest is read and dropped, so that the program never blocks.
bool transfer(Child& child, int input, int output, Fd& to_child, Fd& from_child, Fd& err_from, int err_output) {
    size_t total_error = 0;
    char in_buffer[8192], out_buffer[8192];
    size_t in_offset = 0, in_size = 0, total_output = 0;

    for (;;) {
        if (!child.reaped && !child.collect(WNOHANG)) return false;
        if (child.reaped && !child.group_done) {
            child.group_done = true;
            child.cleanup = cleanup_group(child.pid);
            child.cleanup.reaped += 1 + child.extra_reaped + child.jail_members;
            if (child.cancel_seen && child.spec->on_cleanup)
                child.spec->on_cleanup(child.cleanup.clean ? "CLEANED" : "FAILED", child.cleanup.reaped,
                                       child.cleanup.remaining);
        }
        // A descendant can hold stdout open. Drain buffered bytes after the direct child exits.
        if (child.reaped) to_child.reset();
        if (child.reaped && from_child.get() < 0 && err_from.get() < 0) return true;

        if (!child.check_deadline()) return false;
        const int wake_fd = !child.reaped && child.signals ? child.signals->fd() : -1;
        const int monitor_fd = !child.reaped && child.monitor ? child.monitor->fd() : -1;
        const int control_fd = child.reaped ? -1 : child.control_fd;
        pollfd pipes[]{{from_child.get(), POLLIN, 0}, {to_child.get(), POLLOUT, 0},
                       {wake_fd, POLLIN, 0}, {monitor_fd, POLLIN, 0}, {control_fd, POLLIN, 0},
                       {err_from.get(), POLLIN, 0}};
        const int ready = poll(pipes, 6, child.poll_timeout_ms());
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
                // Keep the bytes up to the limit. The caller kills the group when transfer returns false.
                const size_t room = kMaxOutputBytes - total_output;
                const bool over_limit = static_cast<size_t>(count) > room;
                const ssize_t keep = over_limit && child.spec->report_output_limit ? static_cast<ssize_t>(room)
                                     : count;
                total_output += count;
                if (over_limit && !child.spec->report_output_limit) return false;
                for (ssize_t offset = 0; offset < keep;) {
                    const ssize_t written = write_bytes(output, out_buffer + offset, keep - offset);
                    if (written <= 0) return false;
                    offset += written;
                }
                if (over_limit) {
                    child.output_limit_hit = true;
                    return false;
                }
            }
        }

        if (pipes[5].revents & (POLLIN | POLLHUP)) {
            char error_buffer[4096];
            const ssize_t count = read_bytes(err_from.get(), error_buffer, sizeof error_buffer);
            if (count == 0) err_from.reset();
            else if (count < 0) {
                if (errno != EAGAIN) err_from.reset();
            } else if (total_error < kMaxErrorBytes) {
                const size_t keep = min<size_t>(count, kMaxErrorBytes - total_error);
                total_error += keep;
                if (write_bytes(err_output, error_buffer, keep) < 0) return false;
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

// Child only. Search paths, arguments and environment come from the parent.
void exec_candidates(const char* const* paths, char* const* argv, char* const* envp) {
    bool denied = false;
    for (; *paths; ++paths) {
        execve(*paths, argv, envp);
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

// <root>/run/<32 hex digits>: the workspace layout of the Runner. Empty root if dir is another path.
JailPaths session_paths(const string& dir) {
    constexpr string_view kRunPart = "/run/";
    constexpr size_t kIdLength = 32;
    JailPaths paths;
    const size_t at = dir.rfind(kRunPart);
    if (at == dir.npos || at == 0 || dir.size() != at + kRunPart.size() + kIdLength ||
        dir.find_first_not_of("0123456789abcdef", at + kRunPart.size()) != dir.npos) return paths;
    paths.root = dir.substr(0, at);
    paths.run = paths.root + "/run";
    paths.own = dir;
    return paths;
}

}  // namespace

bool mark_descriptors_cloexec(int first, int end, bool try_close_range) {
    if (try_close_range) {
        if (close_range(first, ~0U, CLOSE_RANGE_CLOEXEC) == 0) return true;
        if (errno != ENOSYS && errno != EINVAL) return false;
    }
    for (int fd = first; fd < end; ++fd) {
        if (fcntl(fd, F_SETFD, FD_CLOEXEC) != 0 && errno != EBADF) return false;
    }
    return true;
}

RunResult execute(const RunSpec& spec, RunnerSignals* signals, ResourceMonitor* monitor) {
    const RunResult failed{"IE", 0, 0};
    if (spec.argv.empty() || (signals && signals->stopping())) return failed;

    // Prepare all child data here. The child must not allocate memory.
    vector<char*> argv;
    for (const string& arg : spec.argv) argv.push_back(const_cast<char*>(arg.c_str()));
    argv.push_back(nullptr);
    char* const* child_argv = argv.data();
    const auto candidates = executable_paths(spec.argv.front());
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
    // A file for the error stream is written by this process, so that its size has a cap.
    const bool keep_errors = !spec.err_path.empty() && spec.err_path != "/dev/null";
    Fd err_file(keep_errors ? open_stream(dir_fd, spec.err_path, write_flags) : -1);
    if (keep_errors && err_file.get() < 0) return failed;
    const int output = spec.output_fd < 0 ? out_file.get() : spec.output_fd;
    if (output < 0) return failed;

    const rlim_t cpu_s = (spec.tl_ms + kCpuTickToleranceMs) / 1000 + 1;  // whole seconds

    const rlim_t as_bytes = (static_cast<rlim_t>(spec.ml_kb) + kAddressSpaceHeadroomKb) * 1024;
    rlimit cpu_limit{}, address_limit{}, task_limit{}, file_limit{}, core_limit{};
    if (!prepare_limit(RLIMIT_CPU, cpu_s, cpu_s + 1, cpu_limit) ||
        !prepare_limit(RLIMIT_FSIZE, kMaxFileBytes, kMaxFileBytes, file_limit) ||
        !prepare_limit(RLIMIT_CORE, kMaxCoreBytes, kMaxCoreBytes, core_limit) ||
        !prepare_limit(RLIMIT_AS, as_bytes, as_bytes, address_limit) ||
        (!spec.skip_task_limit && !prepare_limit(RLIMIT_NPROC, kMaxUserTasks, kMaxUserTasks, task_limit)))
        return failed;

    Fd child_input, to_child, from_child, child_output, error_read, error_write, result_read, result_write;
    Fd err_from, err_to;  // error stream of the program, if it goes to a file
    if (!make_pipe(child_input, to_child) || !make_pipe(from_child, child_output) ||
        !make_pipe(error_read, error_write) || !nonblocking(to_child.get()) ||
        !nonblocking(from_child.get()) ||
        (keep_errors && (!make_pipe(err_from, err_to) || !nonblocking(err_from.get()))) ||
        (spec.jailed && (!make_pipe(result_read, result_write) || !nonblocking(result_read.get()))))
        return failed;

    const auto deadline = spec.enforce_wall_limit ? Clock::now() + chrono::milliseconds(wall_limit_ms(spec.tl_ms))
                                                 : Clock::time_point::max();
    struct sigaction child_interrupt{};
    child_interrupt.sa_handler = SIG_DFL;
    sigemptyset(&child_interrupt.sa_mask);
    const pid_t supervisor = getpid();
    // Prepare the private session view and the environment here. The child must not allocate memory.
    const JailPaths session = spec.jailed && dir ? session_paths(spec.dir) : JailPaths{};
    const JailPaths* mounts = session.root.empty() ? nullptr : &session;
    const string home = spec.dir.empty() ? "/" : spec.dir;
    const vector<string> environment{string("PATH=") + kChildPath, "HOME=" + home,
                                     string("LANG=") + kChildLanguage, "PYTHONDONTWRITEBYTECODE=1"};
    vector<char*> envp;
    for (const string& variable : environment) envp.push_back(const_cast<char*>(variable.c_str()));
    envp.push_back(nullptr);
    rlimit descriptor_limit{};
    const int descriptor_end = getrlimit(RLIMIT_NOFILE, &descriptor_limit) == 0 && descriptor_limit.rlim_cur < kMaxScannedDescriptors
                                   ? static_cast<int>(descriptor_limit.rlim_cur)
                                   : kMaxScannedDescriptors;

    pid_t pid = fork();
    if (pid == 0) {
        bool ready = (!spec.stop_with_supervisor ||
                      // PID 1 of a jail has no parent in its own namespace. getppid() is then 0.
                      (prctl(PR_SET_PDEATHSIG, SIGKILL, 0, 0, 0) == 0 &&
                       (spec.jailed || getppid() == supervisor))) &&
                     setpgid(0, 0) == 0;
        if (ready && spec.jailed) {
            // This process is PID 1 of the jail. It gets a private /proc and hides the other
            // workspaces. It stays as init. The program is its child.
            ready = setup_jail_mounts(mounts);
            const pid_t program = ready ? fork() : -1;
            if (program > 0) run_jail_init(program, result_write.get());
            ready = program == 0;
        }
        // The own workspace is bound at its old path. Enter it by path, so that getcwd() works.
        if (ready && spec.jailed && mounts) ready = chdir(dir) == 0;
        if (ready && (!signals || sigaction(SIGINT, &child_interrupt, nullptr) == 0) &&
            (!dir || mounts || fchdir(dir_fd) == 0) && dup2(child_input.get(), 0) >= 0 &&
            dup2(child_output.get(), 1) >= 0 &&
            (keep_errors ? dup2(err_to.get(), 2) >= 0 : redirect(err, write_flags, 2)) &&
            signal(SIGXFSZ, SIG_DFL) != SIG_ERR &&
            mark_descriptors_cloexec(3, descriptor_end) &&
            // Before the address-space limit: the trace set-up must not run out of memory.
            (!spec.jailed || trace_memory_requests()) &&
            // SIGXCPU at the soft limit, SIGKILL at the hard limit.
            setrlimit(RLIMIT_CPU, &cpu_limit) == 0 && setrlimit(RLIMIT_AS, &address_limit) == 0 &&
            // SIGXFSZ ends a program that writes a file past the limit.
            setrlimit(RLIMIT_FSIZE, &file_limit) == 0 && setrlimit(RLIMIT_CORE, &core_limit) == 0 &&
            (spec.skip_task_limit || setrlimit(RLIMIT_NPROC, &task_limit) == 0)) {
            exec_candidates(child_paths, child_argv, envp.data());
        }
        int child_errno = errno;
        (void)!write_bytes(error_write.get(), &child_errno, sizeof child_errno);
        _exit(127);
    }

    if (pid < 0) return failed;
    const LiveChild live_child(pid);
    // Keep the stdin read end until transfer ends, so writes cannot raise SIGPIPE.
    child_output.reset();
    err_to.reset();
    error_write.reset();
    // The parent must confirm the group before any group signal is allowed.
    if (setpgid(pid, pid) != 0 && getpgid(pid) != pid) {
        (void)!kill(pid, SIGKILL);
        Child child{pid, deadline, signals, monitor};
        return child.collect(0) && child.reaped ? failed : RunResult{"IE", 0, 0, false};
    }
    if (spec.on_started) spec.on_started(pid);
    if (monitor) monitor->watch(pid, deadline, spec.ml_kb, 0, spec.enforce_wall_limit ? spec.tl_ms : 0);
    const auto fallback = monitor && spec.enforce_wall_limit ? deadline + kMonitorDeadlineFallback : deadline;
    Child child{pid, fallback, signals, monitor};
    child.cancel = spec.cancel;
    child.control_fd = spec.control_fd;
    child.spec = &spec;
    result_write.reset();
    const bool transferred = transfer(child, input, output, to_child, from_child, err_from, err_file.get());
    const long sampled_peak_kb = monitor ? monitor->peak_kb() : 0;
    const bool monitor_expired = monitor && monitor->expired();
    if (monitor) monitor->unwatch();
    if (!transferred) {
        if (!child.reaped && (killpg(pid, SIGKILL) == 0 || errno == ESRCH)) child.collect(0);
        const Cleanup cleanup = child.group_done ? child.cleanup : child.reaped ? cleanup_group(pid)
                                                                                 : Cleanup{false, 0, 1};
        return {child.output_limit_hit ? "OLE" : "IE", 0, 0, cleanup.clean, child.cancel_seen, cleanup.reaped,
                cleanup.remaining};
    }
    int child_errno = 0;
    if (read_bytes(error_read.get(), &child_errno, sizeof child_errno) != 0 || out_file.reset() != 0)
        return {"IE", 0, 0, child.cleanup.clean, child.cancel_seen, child.cleanup.reaped, child.cleanup.remaining};
    if (signals && signals->stopping())
        return {"IE", 0, 0, child.cleanup.clean, child.cancel_seen, child.cleanup.reaped, child.cleanup.remaining};
    // In a jail the helper reaped init. The program's own result comes through the pipe.
    // A KILL that ended init too leaves no result, and the status of init stays.
    JailExit program_exit{};
    bool memory_denied = false;
    if (spec.jailed && read_bytes(result_read.get(), &program_exit, sizeof program_exit) == sizeof program_exit) {
        child.status = program_exit.status;
        child.usage = program_exit.usage;
        memory_denied = program_exit.memory_denied;
    }
    const auto& usage = child.usage;
    const int status = child.status;
    // A program that could not get memory and then failed has hit the memory limit.
    const bool crashed = WIFSIGNALED(status) || WEXITSTATUS(status) != 0;

    // Add before the division, so that truncation does not lose 1 ms.
    long long cpu_us = (usage.ru_utime.tv_sec + usage.ru_stime.tv_sec) * 1000000LL +
                       usage.ru_utime.tv_usec + usage.ru_stime.tv_usec;
    RunResult result{"", static_cast<long>(cpu_us / 1000), max(usage.ru_maxrss, sampled_peak_kb),
                     child.cleanup.clean, child.cancel_seen, child.cleanup.reaped, child.cleanup.remaining};
    const bool cpu_limit_signal = WIFSIGNALED(status) && WTERMSIG(status) == SIGXCPU &&
                                  result.cpu_ms + kCpuTickToleranceMs >= spec.tl_ms;
    if (child.timed_out || monitor_expired || cpu_limit_signal || result.cpu_ms > spec.tl_ms)
        result.exit = "TLE";
    else if (child.memory_hit || result.peak_kb > spec.ml_kb || (memory_denied && crashed))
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
