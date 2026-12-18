#undef NDEBUG
#include "runner/execute.hpp"

#include <fcntl.h>
#include <sys/prctl.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cassert>
#include <cerrno>
#include <csignal>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <thread>
#include <vector>

#include "runner/resource_monitor.hpp"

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
    assert(elapsed.count() < wall_limit_ms(tl_ms) + 1500);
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

// A descendant leaves the group with setsid() and ignores SIGTERM. The program exits after it started.
static void check_session_escape() {
    char temporary[] = "/tmp/sharunner-session-XXXXXX";
    assert(mkdtemp(temporary));
    const string dir = temporary;
    const string script =
        "python3 -c 'import os, signal, time\nos.setsid()\nsignal.signal(signal.SIGTERM, signal.SIG_IGN)\n"
        "open(\"" + dir + "/pid\", \"w\").write(str(os.getpid()))\ntime.sleep(30)' & "
        "while [ ! -s " + dir + "/pid ]; do sleep 0.01; done";
    RunSpec spec{{"sh", "-c", script}, "", "", "", "", 5000, 262144};
    spec.enforce_wall_limit = true;
    const RunResult result = execute(spec);
    long descendant = 0;
    ifstream(dir + "/pid") >> descendant;
    assert(descendant > 1);
    assert(result.exit == "EXIT:0" && result.group_clean && result.reaped >= 2 && stopped(descendant));
    filesystem::remove_all(dir);
}

static void check_cancel_and_limit_hooks() {
    // Cancel: the group ignores SIGTERM. TERMINATING comes first, then CLEANED.
    int control[2];
    assert(pipe(control) == 0);
    bool cancel = false;
    vector<string> phases;
    RunSpec spec{{"sh", "-c", "trap '' TERM; (trap '' TERM; sleep 30) & while :; do sleep 1; done"},
                 "", "", "", "", 20000, 262144};
    spec.enforce_wall_limit = true;
    spec.control_fd = control[0];
    spec.cancel = &cancel;
    spec.on_control = [&] {
        char byte;
        if (read(control[0], &byte, 1) == 1) cancel = true;
        return false;
    };
    spec.on_cleanup = [&](const char* phase, int reaped, int remaining) {
        phases.push_back(string(phase) + ":" + to_string(reaped) + ":" + to_string(remaining));
    };
    thread canceller([&] {
        usleep(300000);
        (void)!write(control[1], "x", 1);
    });
    const auto start = chrono::steady_clock::now();
    const RunResult result = execute(spec);
    canceller.join();
    const auto elapsed = chrono::duration_cast<chrono::milliseconds>(chrono::steady_clock::now() - start);
    fprintf(stderr, "  cancel after %lld ms\n", static_cast<long long>(elapsed.count()));
    assert(result.cancelled && result.group_clean && result.reaped >= 1 && result.remaining == 0);
    assert(elapsed.count() >= 300 && elapsed.count() < 1500);
    assert(phases.size() == 2 && phases[0] == "TERMINATING:0:0" && phases[1].rfind("CLEANED:", 0) == 0);
    close(control[0]);
    close(control[1]);

    // Early limit report: TLE comes through the hook once, at the moment of termination.
    vector<string> limits;
    RunSpec loop{{"sh", "-c", "while :; do :; done"}, "", "", "", "", 300, 262144};
    loop.enforce_wall_limit = true;
    loop.on_limit = [&](const char* verdict) { limits.push_back(verdict); };
    assert(execute(loop).exit == "TLE" && limits == vector<string>{"TLE"});

    // Early MLE: the monitor sees the memory and the program is stopped before it ends by itself.
    ResourceMonitor monitor;
    assert(monitor.start());
    limits.clear();
    RunSpec memory{{"python3", "-c", "x = b'a' * (100 * 1024 * 1024)\nimport time\ntime.sleep(10)"},
                   "", "", "", "", 20000, 51200};
    memory.enforce_wall_limit = true;
    memory.on_limit = [&](const char* verdict) { limits.push_back(verdict); };
    const auto memory_start = chrono::steady_clock::now();
    const RunResult over = execute(memory, nullptr, &monitor);
    const auto memory_ms =
        chrono::duration_cast<chrono::milliseconds>(chrono::steady_clock::now() - memory_start).count();
    fprintf(stderr, "  early MLE after %lld ms\n", static_cast<long long>(memory_ms));
    assert(over.exit == "MLE" && limits == vector<string>{"MLE"} && memory_ms < 3000);
}

int main() {
    // Adopt orphaned descendants, as the Runner service does.
    assert(prctl(PR_SET_CHILD_SUBREAPER, 1, 0, 0, 0) == 0);
    check_duplex_pipes();
    check_group_cleanup();
    check_session_escape();
    check_cancel_and_limit_hooks();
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


    // The program does not inherit the environment of the Runner.
    assert(setenv("SHA_TEST_SECRET", "hidden", 1) == 0);
    assert(sh("test -z \"$SHA_TEST_SECRET\" && test -n \"$PATH\" && test \"$LANG\" = C.UTF-8").exit == "EXIT:0");
    assert(sh("test \"$PYTHONDONTWRITEBYTECODE\" = 1").exit == "EXIT:0");
    unsetenv("SHA_TEST_SECRET");

    // File size and core limits: a write past 16 MiB ends the program with SIGXFSZ.
    assert(sh("ulimit -f; ulimit -c").exit == "EXIT:0");
    assert(sh("test \"$(ulimit -c)\" = 0 && test \"$(ulimit -f)\" != unlimited").exit == "EXIT:0");
    assert(run({"python3", "-c", "import resource, signal\n"
                                 "signal.signal(signal.SIGXFSZ, signal.SIG_DFL)\n"
                                 "f = open('/tmp/sharunner-fsize-test', 'wb')\n"
                                 "for i in range(40): f.write(b'A' * (1 << 20)); f.flush()\n"}).exit ==
           "SIG:" + to_string(SIGXFSZ));
    assert(filesystem::file_size("/tmp/sharunner-fsize-test") <= 16 * 1024 * 1024);
    filesystem::remove("/tmp/sharunner-fsize-test");

    // Without close_range, a loop marks each descriptor as close-on-exec.
    for (const bool try_close_range : {true, false}) {
        int ends[2];
        assert(pipe(ends) == 0);
        const pid_t pid = fork();
        if (pid == 0) {
            const int high = dup2(ends[0], 70);
            const bool marked = mark_descriptors_cloexec(3, 100, try_close_range);
            const bool flagged = (fcntl(ends[0], F_GETFD) & FD_CLOEXEC) && (fcntl(ends[1], F_GETFD) & FD_CLOEXEC) &&
                                 (fcntl(high, F_GETFD) & FD_CLOEXEC);
            _exit(marked && flagged && fcntl(0, F_GETFD) >= 0 && !(fcntl(0, F_GETFD) & FD_CLOEXEC) ? 0 : 1);
        }
        int status = 0;
        assert(waitpid(pid, &status, 0) == pid && WIFEXITED(status) && WEXITSTATUS(status) == 0);
        close(ends[0]);
        close(ends[1]);
    }

    assert(waitpid(-1, nullptr, WNOHANG) == -1 && errno == ECHILD);  // no zombie
}
