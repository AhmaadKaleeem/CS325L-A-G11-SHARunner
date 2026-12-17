#pragma once
#include <functional>
#include <string>
#include <sys/types.h>
#include <vector>

struct RunSpec {
    std::vector<std::string> argv;
    std::string dir;       // empty: keep the current directory
    std::string in_path;   // empty: /dev/null (also out_path and err_path)
    std::string out_path;
    std::string err_path;
    long tl_ms;  // CPU time limit
    long ml_kb;  // peak resident memory limit, KiB
    bool skip_task_limit = false;  // no RLIMIT_NPROC, for the compiler
    int input_fd = -1;   // optional borrowed regular file, overrides in_path
    int output_fd = -1;  // optional borrowed regular file, overrides out_path
    bool enforce_wall_limit = false;  // apply tl_ms to elapsed time as well as CPU time
    bool stop_with_supervisor = false;  // isolated helper owns the program's lifetime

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
    std::string exit;  // EXIT:n, SIG:n, TLE, MLE or IE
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
