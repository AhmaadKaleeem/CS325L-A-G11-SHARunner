#include "runner/execute.hpp"
#include "runner/fd.hpp"
#include "runner/prepare.hpp"
#include "runner/resource_monitor.hpp"
#include "runner/signals.hpp"

#include <fcntl.h>
#include <linux/openat2.h>
#include <poll.h>
#include <pthread.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <cstdio>
#include <map>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

using namespace std;

namespace {

constexpr long kFrameLimitBytes = 4096;
constexpr chrono::milliseconds kReplyTimeout{1000};
constexpr string_view kPathChars =
    "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-._/";

bool valid_path(string_view path) {
    if (path.empty() || path.front() != '/' || path.find_first_not_of(kPathChars) != path.npos)
        return false;
    path.remove_prefix(1);
    for (;;) {
        const size_t slash = path.find('/');
        const auto part = path.substr(0, slash);
        if (part.empty() || part == "." || part == "..") return false;
        if (slash == path.npos) return true;
        path.remove_prefix(slash + 1);
    }
}

bool under(const string& path, const string& dir) {
    return path.compare(0, dir.size(), dir) == 0 && path.size() > dir.size() && valid_path(path);
}

bool valid_id(const string& id) {
    return id.size() == 32 && id.find_first_not_of("0123456789abcdef") == string::npos;
}

bool positive(const string& field, int& value) {
    const auto end = field.data() + field.size();
    const auto [next, error] = from_chars(field.data(), end, value);
    return error == errc{} && next == end && value > 0;
}

int open_beneath(int dir, const char* path, int flags, mode_t mode = 0) {
    if (!(flags & O_PATH)) flags |= O_NONBLOCK;
    const open_how how{static_cast<__u64>(flags | O_CLOEXEC), mode,
                       RESOLVE_BENEATH | RESOLVE_NO_SYMLINKS};
    return syscall(SYS_openat2, dir, path, &how, sizeof how);
}

int open_fifo(int dir, const char* name) {
    Fd fd(open_beneath(dir, name, O_RDWR));
    struct stat info{};
    if (fd.get() < 0 || fstat(fd.get(), &info) != 0 || !S_ISFIFO(info.st_mode) ||
        info.st_uid != getuid()) return -1;
    return fcntl(fd.get(), F_DUPFD_CLOEXEC, 3);
}

bool regular(int fd) {
    struct stat info{};
    return fd >= 0 && fstat(fd, &info) == 0 && S_ISREG(info.st_mode) && info.st_uid == getuid();
}

bool same_file(int first, int second) {
    struct stat a{}, b{};
    return first >= 0 && second >= 0 && fstat(first, &a) == 0 && fstat(second, &b) == 0 &&
           a.st_dev == b.st_dev && a.st_ino == b.st_ino;
}

long frame_limit(int fd) {
    return min(kFrameLimitBytes, fpathconf(fd, _PC_PIPE_BUF));
}

bool send_frame(int fd, const string& frame, const RunnerSignals& signals) {
    const long limit = frame_limit(fd);
    if (limit <= 0 || frame.size() >= static_cast<size_t>(limit)) return false;
    const auto deadline = chrono::steady_clock::now() + kReplyTimeout;
    while (!signals.stopping()) {
        const ssize_t count = write(fd, frame.data(), frame.size());
        if (count >= 0) return static_cast<size_t>(count) == frame.size();
        if (errno != EAGAIN && errno != EINTR) return false;
        const auto left = chrono::ceil<chrono::milliseconds>(deadline - chrono::steady_clock::now());
        if (left.count() <= 0) return false;
        pollfd channels[]{{fd, POLLOUT, 0}, {signals.fd(), POLLIN, 0}};
        const int ready = poll(channels, 2, static_cast<int>(left.count()));
        if (ready < 0 && errno == EINTR) continue;
        if (ready <= 0 || ((channels[0].revents | channels[1].revents) &
                           (POLLERR | POLLHUP | POLLNVAL))) return false;
        if (channels[1].revents & POLLIN) {
            vector<ChildExit> exits;
            if (!signals.reap(exits)) return false;
        }
    }
    return true;
}

vector<string> fields(const string& frame) {
    vector<string> result;
    size_t start = 0;
    for (size_t stop = frame.find('|'); stop != string::npos; stop = frame.find('|', start)) {
        result.push_back(frame.substr(start, stop - start));
        start = stop + 1;
    }
    result.push_back(frame.substr(start));
    return result;
}

struct Submission {
    vector<string> request;
    Prepared program;
    int tl_ms;
    int ml_kb;
    map<int, string> tests;
};

class Runner {
public:
    Runner(const string& root, int directory, int replies, RunnerSignals& signals,
           ResourceMonitor& monitor)
        : root_(root), directory_(directory), replies_(replies), signals_(signals), monitor_(monitor) {}

    bool stopping() const { return signals_.stopping(); }

    bool submit(vector<string> message) {
        if (message.size() != 6 || message[0] != "SUB" || !valid_id(message[1])) return true;
        const string id = message[1];
        const string& lang = message[2];
        const string& path = message[3];
        int tl_ms, ml_kb;
        if ((lang != "c" && lang != "cpp" && lang != "python") ||
            !under(path, root_ + "/stage/" + id + "/") ||
            !positive(message[4], tl_ms) || !positive(message[5], ml_kb)) return true;

        const auto found = submissions_.find(id);
        if (found != submissions_.end()) return found->second.request == message;

        Fd source(open_beneath(directory_, relative(path), O_RDONLY));
        if (source.get() < 0) return errno == ELOOP || errno == EXDEV;
        if (!regular(source.get())) return true;
        Prepared program = prepare(id, lang, source.get(), root_, &signals_, &monitor_);
        if (stopping()) return true;
        if (program.internal_error) return false;
        const string bin = program.ok ? program.argv.back() : "-";
        const string status = program.ok ? "OK" : "CE";
        submissions_.emplace(id, Submission{move(message), move(program), tl_ms, ml_kb, {}});
        return send_frame(replies_, "COMPILED|" + id + "|" + status + "|" + bin + "\n", signals_);
    }

    bool run(const vector<string>& message) {
        int ordinal;
        if (message.size() != 4 || message[0] != "RUN" || !valid_id(message[1]) ||
            !positive(message[2], ordinal) || !under(message[3], root_ + "/tests/")) return true;
        const string& id = message[1];
        const auto found = submissions_.find(id);
        if (found == submissions_.end() || !found->second.program.ok) return true;
        Submission& sub = found->second;
        const auto [test, inserted] = sub.tests.emplace(ordinal, message[3]);
        if (!inserted) return test->second == message[3];

        const string name = "output-" + to_string(ordinal);
        string path = sub.program.dir + "/" + name;
        Fd input(open_beneath(directory_, relative(message[3]), O_RDONLY));
        Fd workspace(open_beneath(directory_, relative(sub.program.dir), O_DIRECTORY));
        RunResult result{"IE", 0, 0};
        if (regular(input.get()) && workspace.get() >= 0) {
            Fd output(open_beneath(workspace.get(), name.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0600));
            if (output.get() >= 0) {
                RunSpec spec{sub.program.argv, sub.program.dir, "", "", "", sub.tl_ms, sub.ml_kb};
                spec.input_fd = input.get();
                spec.output_fd = output.get();
                spec.enforce_wall_limit = true;
                result = execute(spec, &signals_, &monitor_);
                if (!result.group_clean) result.exit = "IE";  // cleanup failed: no verdict from this run
                Fd published(open_beneath(directory_, relative(path), O_PATH));
                if (!same_file(output.get(), published.get())) result.exit = "IE";
                if (output.reset() != 0) result.exit = "IE";
                if (result.exit == "IE") unlinkat(workspace.get(), name.c_str(), 0);
            }
        }
        if (result.exit == "IE") path = "-";
        return send_frame(replies_, "RES|" + id + "|" + message[2] + "|" + result.exit + "|" +
                          to_string(result.cpu_ms) + "|" + to_string(result.peak_kb) + "|" + path + "\n", signals_);
    }

private:
    const char* relative(const string& path) const { return path.c_str() + root_.size() + 1; }

    const string& root_;
    int directory_;
    int replies_;
    RunnerSignals& signals_;
    ResourceMonitor& monitor_;
    map<string, Submission> submissions_;
};

struct Inbound {
    explicit Inbound(int fd) : limit(frame_limit(fd)) {}
    long limit;
    string tail;
    bool discard = false;

    bool read_frames(int fd, Runner& runner, bool contest) {
        char bytes[kFrameLimitBytes];
        const ssize_t count = read(fd, bytes, sizeof bytes);
        if (count <= 0) return count < 0 && (errno == EINTR || errno == EAGAIN);
        for (ssize_t i = 0; i < count; ++i) {
            if (runner.stopping()) return true;
            const char byte = bytes[i];
            if (byte == '\n') {
                if (!discard && !tail.empty()) {
                    auto message = fields(tail);
                    if (!(contest ? runner.submit(move(message)) : runner.run(message))) return false;
                }
                tail.clear();
                discard = false;
            } else if (!discard) {
                // Count the newline in the strict frame limit.
                discard = byte == '\r' || byte == '\0' || tail.size() + 2 >= static_cast<size_t>(limit);
                if (!discard) tail.push_back(byte);
            }
        }
        return true;
    }
};

bool serve(const string& root, RunnerSignals& signals, ResourceMonitor& monitor) {
    if (!valid_path(root)) return false;
    Fd directory(open(root.c_str(), O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW));
    struct stat info{};
    if (directory.get() < 0 || fstat(directory.get(), &info) != 0 ||
        info.st_uid != getuid() || (info.st_mode & 077) != 0) return false;
    Fd contest(open_fifo(directory.get(), "contest_to_runner.fifo"));
    Fd checker(open_fifo(directory.get(), "checker_to_runner.fifo"));
    Fd replies(open_fifo(directory.get(), "runner_to_checker.fifo"));
    if (contest.get() < 0 || checker.get() < 0 || replies.get() < 0) return false;

    Runner runner(root, directory.get(), replies.get(), signals, monitor);
    pollfd channels[]{{contest.get(), POLLIN, 0}, {checker.get(), POLLIN, 0}, {signals.fd(), POLLIN, 0}};
    Inbound inputs[]{Inbound(contest.get()), Inbound(checker.get())};
    if (inputs[0].limit <= 0 || inputs[1].limit <= 0) return false;
    while (!signals.stopping()) {
        const int ready = poll(channels, 3, -1);
        if (ready < 0 && errno == EINTR) continue;
        if (ready < 0) return false;
        if (channels[2].revents & (POLLERR | POLLHUP | POLLNVAL)) return false;
        if (channels[2].revents & POLLIN) {
            vector<ChildExit> exits;
            if (!signals.reap(exits)) return false;
        }
        for (int i = 0; i < 2 && !signals.stopping(); ++i) {
            if (channels[i].revents & (POLLERR | POLLHUP | POLLNVAL)) return false;
            if ((channels[i].revents & POLLIN) && !inputs[i].read_frames(channels[i].fd, runner, i == 0))
                return false;
        }
    }
    return true;
}

bool run_service(const string& root) {
    sigset_t signals_to_dispatch;
    sigemptyset(&signals_to_dispatch);
    sigaddset(&signals_to_dispatch, SIGINT);
    sigaddset(&signals_to_dispatch, SIGCHLD);
    if (pthread_sigmask(SIG_BLOCK, &signals_to_dispatch, nullptr) != 0) return false;

    ResourceMonitor monitor;
    if (!monitor.start()) return false;
    bool stopped = false;
    try {
        thread dispatcher([&] {
            pthread_setname_np(pthread_self(), "sha-dispatch");
            RunnerSignals signals;
            stopped = signals.start() && serve(root, signals, monitor);
        });
        dispatcher.join();
    } catch (const system_error&) {
        return false;
    }
    return stopped;
}

}  // namespace

int main(int argc, char* argv[]) {
    if (argc > 2) {
        fputs("Usage: sharunner-runner [session-root]\n", stderr);
        return 2;
    }
    if (getuid() == 0 || geteuid() == 0) {
        fputs("Runner requires an unprivileged user.\n", stderr);
        return 1;
    }
    if (run_service(argc == 2 ? argv[1] : "/tmp/sharunner")) return 0;
    fputs("Runner IPC session failed (IE).\n", stderr);
    return 1;
}
