#pragma once
#include <string>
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
};

struct RunResult {
    std::string exit;  // EXIT:n, SIG:n, TLE, MLE or IE
    long cpu_ms;       // user + system CPU time
    long peak_kb;      // peak resident set size, KiB
};

RunResult execute(const RunSpec& spec);
