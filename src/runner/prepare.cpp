#include "runner/prepare.hpp"

#include "runner/execute.hpp"
#include "runner/fd.hpp"

#include <fcntl.h>
#include <sys/sendfile.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>

using namespace std;

namespace {

constexpr long kCompileCpuLimitMs = 10'000;
constexpr long kCompileMemoryLimitKb = 1024 * 1024;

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
    if (result.ok) {
        if (lang == "python")
            result.argv = {"python3", dir + "/" + name};
        else
            result.argv = {dir + "/prog"};
    }
    return result;
}
