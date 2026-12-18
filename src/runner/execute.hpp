#pragma once
#include <functional>
#include <string>
#include <sys/types.h>
#include <vector>

// Elapsed-time limit for a program with a CPU limit of tl_ms. The CPU limit gives TLE for a program
// that computes. The elapsed limit stops a program that sleeps or blocks. It is larger than the CPU
// limit, so a program that a busy machine slows down does not get a false TLE.
inline long wall_limit_ms(long tl_ms) { return 2 * tl_ms + 1000; }

struct RunSpec {
    std::vector<std::string> argv;
    std::string dir;       // empty: keep the current directory
    std::string in_path;   // empty: /dev/null (also out_path and err_path)
    std::string out_path;
    std::string err_path;
    long tl_ms;  // CPU time limit. The elapsed limit is wall_limit_ms(tl_ms).
    long ml_kb;  // peak resident memory limit, KiB
    bool skip_task_limit = false;  // no RLIMIT_NPROC, for the compiler
    int input_fd = -1;   // optional borrowed regular file, overrides in_path
    int output_fd = -1;  // optional borrowed regular file, overrides out_path
    bool enforce_wall_limit = false;  // also stop the program at wall_limit_ms(tl_ms) of elapsed time
    bool stop_with_supervisor = false;  // isolated helper owns the program's lifetime
    // The caller entered a jail (see jail.hpp). A small init process becomes PID 1 and starts the
    // program as PID 2. It passes the program's exit status out. When it exits, the kernel removes
    // every other process of the jail.
    bool jailed = false;
    // A program that writes more than the output limit gets the result OLE and its output kept up to
    // the limit. Without this flag the result is IE.
    bool report_output_limit = false;

    // Control channel. Runs on the calling thread while the program runs.
    int control_fd = -1;                    // polled for input; -1: none
    std::function<bool()> on_control{};     // control_fd is readable; false: stop polling it
    const bool* cancel = nullptr;           // on_control may set it; the group then gets TERM and KILL
    const bool* external_memory = nullptr;  // a supervisor can report a sampled memory limit
    const bool* external_time = nullptr;    // or the shared monitor's wall deadline
    std::function<void(pid_t)> on_started{};
    // Called when the termination starts for a reason that can be reported at once.
    std::function<void(const char* verdict)> on_limit{};                    // "TLE" or "MLE"
    std::function<void(const char* phase, int reaped, int remaining)> on_cleanup{};  // cancel only
};

struct RunResult {
    std::string exit;  // EXIT:n, SIG:n, TLE, MLE, OLE or IE
    long cpu_ms;       // user + system CPU time
    long peak_kb;      // peak resident set size, KiB
    bool group_clean = true;  // no descendant of the program remained after cleanup
    bool cancelled = false;   // the cancel flag ended the run before the program finished
    int reaped = 0;           // direct child and adopted descendants reaped by cleanup
    int remaining = 0;        // live descendants after cleanup
};

class RunnerSignals;
class ResourceMonitor;

RunResult execute(const RunSpec& spec, RunnerSignals* signals = nullptr,
                  ResourceMonitor* monitor = nullptr);

// Service shutdown only, after all execution helpers were joined and reaped.
bool clean_adopted_children();

// Marks the descriptors from first up to, not including, end as close-on-exec. Uses
// close_range() when the kernel has it (Linux 5.11). If close_range is missing or fails with
// ENOSYS or EINVAL, it sets the flag on each descriptor. A closed descriptor is skipped. Calls
// only async-signal-safe functions. try_close_range = false forces the fallback, for tests.
bool mark_descriptors_cloexec(int first, int end, bool try_close_range = true);
