#undef NDEBUG
#include "runner/execute.hpp"

#include <sys/wait.h>
#include <unistd.h>

#include <cassert>
#include <cerrno>
#include <csignal>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>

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

static void check_duplex_pipes() {
    char temporary[] = "/tmp/sharunner-duplex-XXXXXX";
    assert(mkdtemp(temporary));
    const string dir = temporary;
    const string data(512 * 1024, 'i');
    ofstream(dir + "/input", ios::binary) << data;
    const RunSpec spec{{"python3", "-c",
                        "import os, stat, sys\n"
                        "assert all(stat.S_ISFIFO(os.fstat(fd).st_mode) for fd in (0, 1))\n"
                        "sys.stdout.buffer.write(b'o' * (512 * 1024))\n"
                        "sys.stdout.buffer.write(sys.stdin.buffer.read())"},
                       dir, "input", "output", "", 5000, 262144};
    assert(execute(spec).exit == "EXIT:0");
    ifstream output(dir + "/output", ios::binary);
    const string actual{istreambuf_iterator<char>(output), istreambuf_iterator<char>()};
    assert(actual == string(512 * 1024, 'o') + data);
    filesystem::remove_all(dir);
}

// True when the process is gone or only a zombie that awaits its parent.
static bool stopped(long pid) {
    ifstream stat("/proc/" + to_string(pid) + "/stat");
    string line;
    if (!getline(stat, line)) return true;
    return line.substr(line.rfind(')') + 2, 1) == "Z";
}

// A descendant ignores SIGTERM and writes its PID to a file. Returns the run and that PID.
static RunResult run_with_descendant(const char* tail, long tl_ms, long& descendant) {
    char temporary[] = "/tmp/sharunner-group-XXXXXX";
    assert(mkdtemp(temporary));
    const string dir = temporary;
    const string script = "(trap '' TERM; sleep 30) & echo $! > " + dir + "/pid; " + tail;
    const auto start = chrono::steady_clock::now();
    RunSpec spec{{"sh", "-c", script}, "", "", "", "", tl_ms, 262144};
    spec.enforce_wall_limit = true;
    const RunResult result = execute(spec);
    const auto elapsed = chrono::duration_cast<chrono::milliseconds>(chrono::steady_clock::now() - start);
    fprintf(stderr, "  elapsed %lld ms\n", static_cast<long long>(elapsed.count()));
    assert(elapsed.count() < tl_ms + 1500);
    ifstream(dir + "/pid") >> descendant;
    assert(descendant > 1);
    filesystem::remove_all(dir);
    return result;
}

static void check_group_cleanup() {
    long descendant = 0;
    // The program exits but its descendant keeps running and holds stdout.
    RunResult left = run_with_descendant("exit 0", 5000, descendant);
    assert(left.exit == "EXIT:0" && left.group_clean && stopped(descendant));
    // The program loops past the limit and its descendant ignores SIGTERM.
    RunResult loop = run_with_descendant("while :; do :; done", 1000, descendant);
    assert(loop.exit == "TLE" && loop.group_clean && stopped(descendant));
}

int main() {
    check_duplex_pipes();
    check_group_cleanup();
    RunResult ok = run({"/bin/true"});
    assert(ok.exit == "EXIT:0" && ok.peak_kb > 0);
    assert(run({"/bin/false"}).exit == "EXIT:1");
    assert(execute({{"/bin/cat"}, "", "/dev/null", "/dev/null", "", 1000, 65536}).exit == "EXIT:0");
    assert(sh("kill -SEGV $$").exit == "SIG:11");
    assert(sh("kill -XCPU $$").exit == "SIG:" + to_string(SIGXCPU));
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
