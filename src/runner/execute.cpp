#include "runner/execute.hpp"
#include "runner/fd.hpp"
#include "runner/resource_monitor.hpp"
#include "runner/signals.hpp"

#include <fcntl.h>
#include <poll.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <limits>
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

// The program runs in its own process group, so its group ID is its PID.
bool group_gone(pid_t group) {
    return killpg(group, 0) < 0 && errno == ESRCH;
}

bool wait_group_gone(pid_t group) {
    const auto stop = Clock::now() + kTerminationGrace;
    while (!group_gone(group)) {
        if (Clock::now() >= stop) return false;
        usleep(5000);
    }
    return true;
}

// SIGTERM, a grace period, then SIGKILL. Descendants that stay in the group do not survive.
bool cleanup_group(pid_t group) {
    if (group_gone(group)) return true;
    killpg(group, SIGTERM);
    if (wait_group_gone(group)) return true;
    killpg(group, SIGKILL);
    return wait_group_gone(group);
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
    bool group_clean = true;

    bool collect(int options) {
        if (signals) {
            vector<ChildExit> exits;
            if (!signals->reap(exits, options == 0)) return false;
            for (const auto& exit : exits) {
                if (exit.pid != pid) continue;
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
        const bool expired = !terminating && monitor && monitor->expired();
        if (now < deadline && !expired && (!stopping || terminating)) return true;

        if (killpg(pid, terminating ? SIGKILL : SIGTERM) < 0 && errno != ESRCH) return false;
        if (!terminating) timed_out = !stopping;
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
            child.group_clean = cleanup_group(child.pid);
        }
        // A descendant can hold stdout open. Drain buffered bytes after the direct child exits.
        if (child.reaped) to_child.reset();
        if (child.reaped && from_child.get() < 0) return true;

        if (!child.check_deadline()) return false;
        const int wake_fd = !child.reaped && child.signals ? child.signals->fd() : -1;
        const int monitor_fd = !child.reaped && child.monitor ? child.monitor->fd() : -1;
        pollfd pipes[]{{from_child.get(), POLLIN, 0}, {to_child.get(), POLLOUT, 0},
                       {wake_fd, POLLIN, 0}, {monitor_fd, POLLIN, 0}};
        const int ready = poll(pipes, 4, child.poll_timeout_ms());
        if (ready < 0 && errno == EINTR) continue;
        if (ready < 0 || (pipes[0].revents & (POLLERR | POLLNVAL)) ||
            (pipes[1].revents & (POLLERR | POLLHUP | POLLNVAL)) ||
            ((pipes[2].revents | pipes[3].revents) & (POLLERR | POLLHUP | POLLNVAL))) return false;
        if ((pipes[3].revents & POLLIN) && !child.monitor->drain()) return false;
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
    pid_t pid = fork();
    if (pid == 0) {
        if (setpgid(0, 0) == 0 && (!signals || sigaction(SIGINT, &child_interrupt, nullptr) == 0) &&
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
    // Keep the stdin read end until transfer ends, so writes cannot raise SIGPIPE.
    child_output.reset();
    error_write.reset();
    setpgid(pid, pid);  // Also done in the child. Whichever runs first wins, so the group exists.
    if (monitor) monitor->watch(pid, deadline);
    const auto fallback = monitor && spec.enforce_wall_limit ? deadline + kMonitorDeadlineFallback : deadline;
    Child child{pid, fallback, signals, monitor};
    const bool transferred = transfer(child, input, output, to_child, from_child);
    const long sampled_peak_kb = monitor ? monitor->peak_kb() : 0;
    const bool monitor_expired = monitor && monitor->expired();
    if (monitor) monitor->unwatch();
    if (!transferred) {
        if (!child.reaped && killpg(pid, SIGKILL) == 0) child.collect(0);
        if (child.reaped) cleanup_group(pid);
        return failed;
    }
    int child_errno = 0;
    if (read_bytes(error_read.get(), &child_errno, sizeof child_errno) != 0 || out_file.reset() != 0)
        return failed;
    if (signals && signals->stopping()) return failed;
    const auto& usage = child.usage;
    const int status = child.status;

    // Add before the division, so that truncation does not lose 1 ms.
    long long cpu_us = (usage.ru_utime.tv_sec + usage.ru_stime.tv_sec) * 1000000LL +
                       usage.ru_utime.tv_usec + usage.ru_stime.tv_usec;
    RunResult result{"", static_cast<long>(cpu_us / 1000), max(usage.ru_maxrss, sampled_peak_kb),
                     child.group_clean};
    const bool cpu_limit_signal = WIFSIGNALED(status) && WTERMSIG(status) == SIGXCPU &&
                                  result.cpu_ms + kCpuTickToleranceMs >= spec.tl_ms;
    if (child.timed_out || monitor_expired || cpu_limit_signal || result.cpu_ms > spec.tl_ms)
        result.exit = "TLE";
    else if (result.peak_kb > spec.ml_kb)
        result.exit = "MLE";
    else if (WIFSIGNALED(status))
        result.exit = "SIG:" + to_string(WTERMSIG(status));
    else
        result.exit = "EXIT:" + to_string(WEXITSTATUS(status));
    return result;
}
