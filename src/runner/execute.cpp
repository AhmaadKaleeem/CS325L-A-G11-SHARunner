#include "runner/execute.hpp"

#include <fcntl.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <csignal>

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

// Child only. Async-signal-safe calls only.
bool redirect(const char* path, int flags, int target_fd) {
    int fd = open(path, flags, 0600);
    return fd >= 0 && dup2(fd, target_fd) >= 0;
}

const char* or_null(const string& path) {
    return path.empty() ? "/dev/null" : path.c_str();
}

// Child only. An inherited lower hard limit wins, because a process cannot raise it.
bool limit(int resource, rlim_t soft, rlim_t hard) {
    rlimit current{};
    if (getrlimit(resource, &current) != 0) return false;
    rlimit wanted{min(soft, current.rlim_max), min(hard, current.rlim_max)};
    return setrlimit(resource, &wanted) == 0;
}

}  // namespace

RunResult execute(const RunSpec& spec) {
    const RunResult failed{"IE", 0, 0};
    if (spec.argv.empty()) return failed;

    // Prepare all child data here. The child must not allocate memory.
    vector<char*> argv;
    for (const string& arg : spec.argv) argv.push_back(const_cast<char*>(arg.c_str()));
    argv.push_back(nullptr);
    const char* dir = spec.dir.empty() ? nullptr : spec.dir.c_str();
    const char* in = or_null(spec.in_path);
    const char* out = or_null(spec.out_path);
    const char* err = or_null(spec.err_path);
    const int write_flags = O_WRONLY | O_CREAT | O_TRUNC;

    const rlim_t cpu_s = (spec.tl_ms + kCpuTickToleranceMs) / 1000 + 1;  // whole seconds

    const rlim_t as_bytes = (static_cast<rlim_t>(spec.ml_kb) + kAddressSpaceHeadroomKb) * 1024;

    int error_pipe[2];  // data on this pipe: the child did not reach the program
    if (pipe2(error_pipe, O_CLOEXEC) != 0) return failed;
    // The child replaces descriptors 0 to 2. Keep the write end above them.
    const int write_end = fcntl(error_pipe[1], F_DUPFD_CLOEXEC, 3);
    close(error_pipe[1]);
    if (write_end < 0) {
        close(error_pipe[0]);
        return failed;
    }
    error_pipe[1] = write_end;

    pid_t pid = fork();
    if (pid == 0) {
        if ((!dir || chdir(dir) == 0) && redirect(in, O_RDONLY, 0) &&
            redirect(out, write_flags, 1) && redirect(err, write_flags, 2) &&
            close_range(3, ~0U, CLOSE_RANGE_CLOEXEC) == 0 &&
            // SIGXCPU at the soft limit, SIGKILL at the hard limit.
            limit(RLIMIT_CPU, cpu_s, cpu_s + 1) && limit(RLIMIT_AS, as_bytes, as_bytes) &&
            (spec.skip_task_limit || limit(RLIMIT_NPROC, kMaxUserTasks, kMaxUserTasks))) {
            execvp(argv[0], argv.data());
        }
        int child_errno = errno;
        (void)!write(error_pipe[1], &child_errno, sizeof child_errno);
        _exit(127);
    }

    close(error_pipe[1]);
    int child_errno = 0;
    ssize_t got = 0;
    if (pid > 0) {
        do got = read(error_pipe[0], &child_errno, sizeof child_errno);
        while (got < 0 && errno == EINTR);
    }
    close(error_pipe[0]);
    if (pid < 0) return failed;

    int status = 0;
    rusage usage{};
    pid_t reaped;
    do reaped = wait4(pid, &status, 0, &usage);
    while (reaped < 0 && errno == EINTR);
    if (reaped != pid || got != 0) return failed;

    // Add before the division, so that truncation does not lose 1 ms.
    long long cpu_us = (usage.ru_utime.tv_sec + usage.ru_stime.tv_sec) * 1000000LL +
                       usage.ru_utime.tv_usec + usage.ru_stime.tv_usec;
    RunResult result{"", static_cast<long>(cpu_us / 1000), usage.ru_maxrss};
    if ((WIFSIGNALED(status) && WTERMSIG(status) == SIGXCPU) || result.cpu_ms > spec.tl_ms)
        result.exit = "TLE";
    else if (result.peak_kb > spec.ml_kb)
        result.exit = "MLE";
    else if (WIFSIGNALED(status))
        result.exit = "SIG:" + to_string(WTERMSIG(status));
    else
        result.exit = "EXIT:" + to_string(WEXITSTATUS(status));
    return result;
}
