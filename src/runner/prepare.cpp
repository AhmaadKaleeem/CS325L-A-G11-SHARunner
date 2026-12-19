#include "runner/prepare.hpp"

#include "runner/execute.hpp"
#include "runner/fd.hpp"

#include <fcntl.h>
#include <sys/sendfile.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <csignal>

using namespace std;

namespace {

constexpr long kCompileCpuLimitMs = 10'000;
constexpr long kCompileMemoryLimitKb = 1024 * 1024;
// Compiler messages above this size are cut. A macro bomb can write many MiB of them.
constexpr off_t kDiagLimitBytes = 64 * 1024;

bool valid_id(const string& id) {
    return id.size() == 32 && id.find_first_not_of("0123456789abcdef") == string::npos;
}

// Makes the directory, or accepts one that only this user can use. A symlink is refused.
bool private_dir(const string& path) {
    if (mkdir(path.c_str(), 0700) != 0 && errno != EEXIST) return false;
    struct stat info{};
    return lstat(path.c_str(), &info) == 0 && S_ISDIR(info.st_mode) && info.st_uid == getuid() &&
           (info.st_mode & 077) == 0;
}

bool copy_source(int in, const string& to) {
    if (in < 0) return false;
    struct stat info{};
    if (fstat(in, &info) != 0 || !S_ISREG(info.st_mode)) return false;
    Fd out(open(to.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600));
    if (out.get() < 0) return false;
    off_t offset = 0;
    ssize_t sent;
    do sent = sendfile(out.get(), in, &offset, 1 << 20);
    while (sent > 0 || (sent < 0 && errno == EINTR));
    return sent == 0 && out.reset() == 0;
}

// Why a limit or a signal ended the compiler. Empty if the compiler ended in another way.
string compile_stop_reason(const string& exit) {
    if (exit == "TLE") return "time limit";
    if (exit == "MLE") return "memory limit";
    if (exit == "OLE") return "output limit";
    if (exit == "SIG:" + to_string(SIGXFSZ)) return "file size limit";
    if (exit.compare(0, 4, "SIG:") == 0) return "signal " + exit.substr(4);
    return "";
}

// Cuts the compiler messages to kDiagLimitBytes. Adds a line if they were cut, and a line that
// names the reason why the compiler stopped (reason can be empty).
bool note_diagnostics(const string& diag_path, const string& reason) {
    Fd file(open(diag_path.c_str(), O_WRONLY | O_CREAT | O_NOFOLLOW | O_CLOEXEC, 0600));
    struct stat info{};
    if (file.get() < 0 || fstat(file.get(), &info) != 0 || !S_ISREG(info.st_mode)) return false;
    off_t end = min(info.st_size, kDiagLimitBytes);
    if (info.st_size > end && ftruncate(file.get(), end) != 0) return false;
    string line;
    if (end >= kDiagLimitBytes) line += "\n[Compiler messages cut at " + to_string(kDiagLimitBytes) + " bytes]\n";
    if (!reason.empty()) line += string(line.empty() && end > 0 ? "\n" : "") + "Compile stopped: " + reason + "\n";
    const char* at = line.data();
    for (size_t left = line.size(); left > 0;) {
        const ssize_t count = pwrite(file.get(), at, left, end);
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) return false;
        at += count;
        end += count;
        left -= count;
    }
    return file.reset() == 0;
}

}  // namespace

Prepared prepare(const string& id, const string& lang, const string& src_path,
                 const string& root) {
    // O_NONBLOCK prevents a FIFO open from waiting.
    Fd source(open(src_path.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC));
    return prepare(id, lang, source.get(), root);
}

Prepared prepare(const string& id, const string& lang, int source_fd, const string& root,
                 RunnerSignals* signals, ResourceMonitor* monitor,
                 const function<RunResult(const RunSpec&)>& run_compiler) {
    Prepared result{false, {}, "", "", true};

    string name;
    if (lang == "c") name = "main.c";
    if (lang == "cpp") name = "main.cpp";
    if (lang == "python") name = "main.py";
    if (name.empty() || !valid_id(id)) return result;

    const string dir = root + "/run/" + id;
    // mkdir of the workspace fails for a used id, so old files cannot affect this run.
    if (!private_dir(root) || !private_dir(root + "/run") || mkdir(dir.c_str(), 0700) != 0)
        return result;
    result.dir = dir;

    if (!copy_source(source_fd, dir + "/" + name)) return result;

    // The names are relative, so that compiler messages do not show private paths.
    vector<string> compile;
    if (lang == "c") compile = {"gcc", "-O2", "-std=c17", name, "-o", "prog", "-lm"};
    if (lang == "cpp") compile = {"g++", "-O2", "-std=c++17", name, "-o", "prog"};
    if (lang == "python") compile = {"python3", "-m", "py_compile", name};

    result.diag_path = dir + "/diag.txt";
    RunSpec spec{compile, dir, "", "", result.diag_path, kCompileCpuLimitMs,
                 kCompileMemoryLimitKb};
    spec.skip_task_limit = true;  // the limit counts all tasks of the user: it can give a false CE
    spec.enforce_wall_limit = true;
    RunResult run = run_compiler ? run_compiler(spec) : execute(spec, signals, monitor);
    result.ok = run.exit == "EXIT:0";
    result.internal_error = run.exit.compare(0, 5, "EXIT:") != 0;
    // A limit or a signal that stops the compiler is a fault of the source, so it is CE. A cancel
    // or a failure to start the compiler stays IE.
    const string stop = run.cancelled ? "" : compile_stop_reason(run.exit);
    if (!stop.empty()) result.internal_error = !note_diagnostics(result.diag_path, stop);
    else if (run.exit != "IE") note_diagnostics(result.diag_path, "");  // keeps the file under the cap
    if (result.ok) {
        if (lang == "python")
            result.argv = {"python3", dir + "/" + name};
        else
            result.argv = {dir + "/prog"};
    }
    return result;
}
