#include "runner/prepare.hpp"

#include "runner/execute.hpp"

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

// Opens the source one time, so that a change of the path cannot change the file.
// O_NONBLOCK: the open of a FIFO must not wait.
bool copy_source(const string& from, const string& to) {
    const int in = open(from.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (in < 0) return false;
    struct stat info{};
    const int out = fstat(in, &info) == 0 && S_ISREG(info.st_mode)
                        ? open(to.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600)
                        : -1;
    ssize_t sent = -1;
    if (out >= 0) {
        do sent = sendfile(out, in, nullptr, 1 << 20);
        while (sent > 0 || (sent < 0 && errno == EINTR));
        close(out);
    }
    close(in);
    return sent == 0;
}

}  // namespace

Prepared prepare(const string& id, const string& lang, const string& src_path,
                 const string& root) {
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

    if (!copy_source(src_path, dir + "/" + name)) return result;

    // The names are relative, so that compiler messages do not show private paths.
    vector<string> compile;
    if (lang == "c") compile = {"gcc", "-O2", "-std=c17", name, "-o", "prog", "-lm"};
    if (lang == "cpp") compile = {"g++", "-O2", "-std=c++17", name, "-o", "prog"};
    if (lang == "python") compile = {"python3", "-m", "py_compile", name};

    result.diag_path = dir + "/diag.txt";
    RunSpec spec{compile, dir, "", "", result.diag_path, kCompileCpuLimitMs,
                 kCompileMemoryLimitKb};
    spec.skip_task_limit = true;  // the limit counts all tasks of the user: it can give a false CE
    RunResult run = execute(spec);
    result.ok = run.exit == "EXIT:0";
    result.internal_error = run.exit == "IE";
    if (result.ok) {
        if (lang == "python")
            result.argv = {"python3", dir + "/" + name};
        else
            result.argv = {dir + "/prog"};
    }
    return result;
}
