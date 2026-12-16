#undef NDEBUG
#include "runner/execute.hpp"

#include <sys/wait.h>
#include <unistd.h>

#include <cassert>
#include <cerrno>
#include <cstdio>

using namespace std;

static RunResult run(vector<string> argv, long tl_ms = 5000, long ml_kb = 262144) {
    RunResult r = execute({argv, "", "", "", "", tl_ms, ml_kb});
    printf("%-40.40s %-7s %ld ms %ld KiB\n", argv.empty() ? "(empty)" : argv.back().c_str(), r.exit.c_str(), r.cpu_ms,
                r.peak_kb);
    return r;
}

static RunResult sh(const char* script, long tl_ms = 5000, long ml_kb = 262144) {
    return run({"sh", "-c", script}, tl_ms, ml_kb);
}

int main() {
    RunResult ok = run({"/bin/true"});
    assert(ok.exit == "EXIT:0" && ok.peak_kb > 0);
    assert(run({"/bin/false"}).exit == "EXIT:1");
    assert(sh("kill -SEGV $$").exit == "SIG:11");
    assert(run({"/no/such/file"}).exit == "IE");
    assert(run({}).exit == "IE");
    assert(execute({{"/bin/true"}, "/no/such/dir", "", "", "", 1000, 65536}).exit == "IE");

    // Limits
    const char* loop = "while :; do :; done";
    RunResult cpu = sh(loop, 1000);
    assert(cpu.exit == "TLE" && cpu.cpu_ms >= 900 && cpu.cpu_ms < 2900);
    // Ignores SIGXCPU: the hard limit kills it with SIGKILL.
    assert(sh("trap '' XCPU; while :; do :; done", 1000).exit == "TLE");
    // Catches SIGXCPU and exits normally at the soft limit.
    assert(run({"python3", "-c",
                "import os,signal\nsignal.signal(signal.SIGXCPU,lambda *a:os._exit(0))\n"
                "while True: pass"}, 1000).exit == "TLE");
    // Just inside tl_ms is not TLE.
    assert(run({"python3", "-c", "import time\nwhile time.process_time()<0.98: pass"}, 1000).exit ==
           "EXIT:0");
    // Under the whole-second kernel limit, but over tl_ms.
    assert(run({"python3", "-c",
                "import time\nwhile time.process_time()<0.7: pass"}, 500).exit == "TLE");
    const char* keep_100mb = "x = b'a' * (100 * 1024 * 1024)";
    RunResult mem = run({"python3", "-c", keep_100mb}, 5000, 51200);
    assert(mem.exit == "MLE" && mem.peak_kb > 51200);
    assert(run({"python3", "-c", keep_100mb}, 5000, 262144).exit == "EXIT:0");
    assert(sh("kill -SEGV $$", 1000, 65536).exit == "SIG:11");
    // The process limit is in force.
    assert(run({"grep", "-Eq", "^Max processes +4096 +4096 ", "/proc/self/limits"}).exit == "EXIT:0");
    // The compile step skips the process limit.
    RunSpec no_task_limit{
        {"grep", "-Eq", "^Max processes +4096 +4096 ", "/proc/self/limits"},
        "", "", "", "", 1000, 65536};
    no_task_limit.skip_task_limit = true;
    assert(execute(no_task_limit).exit == "EXIT:1");
    // An exec error stays IE when the Runner has no stdin and stdout.
    const int saved_in = dup(0), saved_out = dup(1);
    close(0);
    close(1);
    const RunResult missing = execute({{"/no/such/file"}, "", "", "", "", 1000, 65536});
    assert(dup2(saved_in, 0) == 0 && dup2(saved_out, 1) == 1);
    close(saved_in);
    close(saved_out);
    assert(missing.exit == "IE");
    // The program does not inherit descriptors of the Runner.
    assert(dup2(1, 9) == 9);
    assert(sh("test ! -e /proc/self/fd/9").exit == "EXIT:0");
    close(9);

    assert(waitpid(-1, nullptr, WNOHANG) == -1 && errno == ECHILD);  // no zombie
}
