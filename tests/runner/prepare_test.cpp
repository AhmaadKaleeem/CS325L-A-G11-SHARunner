#undef NDEBUG
#include "runner/execute.hpp"
#include "runner/prepare.hpp"

#include <fcntl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cassert>
#include <cerrno>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>

using namespace std;

namespace fs = filesystem;

static string tmp;  // private directory of this test run

static string new_id() {
    static int count = 0;
    char id[33];
    snprintf(id, sizeof id, "%016lx%016x", static_cast<long>(time(nullptr)) ^ getpid(),
                  ++count + getpid() * 1000);
    return id;
}

static string write_source(const string& text) {
    string path = tmp + "/source";
    ofstream(path) << text;
    return path;
}

static string read_file(const string& path) {
    ifstream file(path);
    return {istreambuf_iterator<char>(file), {}};
}

// Prepares and runs one program. Returns the outcome and sets the output.
static string judge(const char* lang, const char* source, string& output) {
    Prepared p = prepare(new_id(), lang, write_source(source), tmp);
    if (!p.ok) {
        string verdict = p.internal_error ? "IE" : "CE";
        if (verdict == "CE") assert(!read_file(p.diag_path).empty());
        if (!p.dir.empty()) fs::remove_all(p.dir);
        return verdict;
    }
    string out = p.dir + "/out";
    RunResult r = execute({p.argv, p.dir, "", out, "", 1000, 51200});
    output = read_file(out);
    printf("%-6s %-7s %ld ms %ld KiB\n", lang, r.exit.c_str(), r.cpu_ms, r.peak_kb);
    fs::remove_all(p.dir);
    return r.exit;
}

struct Case {
    const char* lang;
    const char* correct;
    const char* wrong;
    const char* crash;
    const char* crash_exit;
    const char* loop;
    const char* syntax_error;
    const char* big_memory;
};

int main() {
    char pattern[] = "/tmp/prepare_test.XXXXXX";
    assert(mkdtemp(pattern));
    tmp = pattern;

    const Case cases[] = {
        {"c", "#include <stdio.h>\n#include <math.h>\nint main(){printf(\"%.0f\\n\", sqrt(1764.0));}",
         "#include <stdio.h>\nint main(){puts(\"41\");}",
         "int main(){volatile int* p = 0; return *p;}", "SIG:11", "int main(){for(;;){}}",
         "int main( {",
         "#include <stdlib.h>\n#include <string.h>\nint main(){size_t n=100<<20; char* p=malloc(n);"
         "memset(p,1,n); volatile char* q=p; return q[n-1]-1;}"},
        {"cpp", "#include <iostream>\nusing namespace std;\nint main(){cout << 42 << '\\n';}",
         "#include <iostream>\nusing namespace std;\nint main(){cout << 41 << '\\n';}",
         "#include <cstdlib>\nusing namespace std;\nint main(){abort();}", "SIG:6",
         "int main(){volatile int x = 0; for(;;) x = x + 1;}", "int main( {",
         "#include <vector>\nusing namespace std;\nint main(){vector<char> v(100<<20, 1); volatile char* q=v.data(); return q[(100<<20)-1]-1;}"},
        {"python", "print(42)", "print(41)", "raise SystemExit(3)", "EXIT:3", "while True: pass",
         "def (:", "x = b'a' * (100 << 20)"},
    };
    for (const Case& c : cases) {
        string out;
        assert(judge(c.lang, c.correct, out) == "EXIT:0" && out == "42\n");
        assert(judge(c.lang, c.wrong, out) == "EXIT:0" && out == "41\n");
        assert(judge(c.lang, c.crash, out) == c.crash_exit);
        assert(judge(c.lang, c.loop, out) == "TLE");
        assert(judge(c.lang, c.syntax_error, out) == "CE");
        assert(judge(c.lang, c.big_memory, out) == "MLE");
    }

    const string source = write_source("print(1)");
    for (const char* bad : {"../x", "0123456789abcdef0123456789abcde", "0123456789ABCDEF0123456789abcdef",
                            "0123456789abcdef/123456789abcdef", ""}) {
        Prepared p = prepare(bad, "python", source, tmp);
        assert(!p.ok && p.internal_error && p.dir.empty());
    }
    assert(prepare(new_id(), "java", source, tmp).internal_error);
    assert(symlink("/etc/hostname", (tmp + "/link").c_str()) == 0);
    assert(mkfifo((tmp + "/fifo").c_str(), 0600) == 0);
    for (const char* bad : {"/missing", "/link", "/fifo"}) {
        Prepared p = prepare(new_id(), "python", tmp + bad, tmp);
        assert(!p.ok && p.internal_error);
        fs::remove_all(p.dir);  // the workspace exists, so the caller removes it
    }

    // A used id is refused. The workspace is private.
    const string id = new_id();
    Prepared first = prepare(id, "python", source, tmp);
    struct stat info{};
    assert(first.ok && stat(first.dir.c_str(), &info) == 0 && (info.st_mode & 0777) == 0700);
    assert(first.dir == tmp + "/run/" + id);
    assert(prepare(id, "python", source, tmp).internal_error);
    fs::remove_all(first.dir);

    // A root that is a symlink, or that other users can write, is refused.
    assert(mkdir((tmp + "/real").c_str(), 0700) == 0);
    assert(symlink((tmp + "/real").c_str(), (tmp + "/root_link").c_str()) == 0);
    assert(prepare(new_id(), "python", source, tmp + "/root_link").internal_error);
    assert(chmod((tmp + "/real").c_str(), 0777) == 0);
    assert(prepare(new_id(), "python", source, tmp + "/real").internal_error);

    // A compiler that a signal ends gives CE with a diagnostic line. The source caused it.
    const string tool = tmp + "/gcc";
    ofstream(tool) << "#!/bin/sh\nkill -TERM $$\n";
    assert(chmod(tool.c_str(), 0700) == 0);
    const string saved_path = getenv("PATH");
    assert(setenv("PATH", tmp.c_str(), 1) == 0);
    const Prepared tool_failure = prepare(new_id(), "c", write_source("int main(void) {}"), tmp);
    assert(setenv("PATH", saved_path.c_str(), 1) == 0);
    assert(!tool_failure.ok && !tool_failure.internal_error);
    assert(read_file(tool_failure.diag_path).find("Compile stopped: signal 15") != string::npos);

    // A missing compiler is an infrastructure failure.
    assert(setenv("PATH", (tmp + "/nowhere").c_str(), 1) == 0);
    const Prepared no_tool = prepare(new_id(), "c", write_source("int main(void) {}"), tmp);
    assert(setenv("PATH", saved_path.c_str(), 1) == 0);
    assert(!no_tool.ok && no_tool.internal_error);

    // A compiler that a limit ends gives CE, also.
    for (const char* stop : {"TLE", "MLE"}) {
        const RunResult limited{stop, 0, 0};
        const int source_fd = open(write_source("int x;").c_str(), O_RDONLY);
        const Prepared p = prepare(new_id(), "c", source_fd, tmp,
                                   nullptr, nullptr, [&](const RunSpec&) { return limited; });
        close(source_fd);
        assert(!p.ok && !p.internal_error);
        assert(read_file(p.diag_path).find(string("Compile stopped: ") + (string(stop) == "TLE" ? "time limit" : "memory limit")) != string::npos);
    }

    fs::remove_all(tmp);
    assert(waitpid(-1, nullptr, WNOHANG) == -1 && errno == ECHILD);  // no zombie
}
