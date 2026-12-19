#include "runner/execute.hpp"
#include "runner/execution_client.hpp"
#include "runner/execution_host.hpp"
#include "runner/fd.hpp"
#include "runner/jail.hpp"
#include "runner/job_pool.hpp"
#include "runner/prepare.hpp"
#include "runner/resource_monitor.hpp"
#include "runner/signals.hpp"

#include <fcntl.h>
#include <linux/openat2.h>
#include <poll.h>
#include <pthread.h>
#include <sys/resource.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <filesystem>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

using namespace std;

namespace {

constexpr long kFrameLimitBytes = 4096;
constexpr size_t kPendingReplies = 256;
// Each queued SUB holds one open source file. Keep this far below the descriptor limit.
constexpr size_t kQueueLimit = 256;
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

class Replies {
public:
    explicit Replies(int fd) : fd_(fd), limit_(frame_limit(fd)) {}
    bool push(string frame) {
        if (limit_ <= 0 || frame.size() >= static_cast<size_t>(limit_) || frames_.size() >= kPendingReplies)
            return false;
        if (frames_.empty()) reset_deadline();
        frames_.push_back(move(frame));
        return true;
    }
    bool flush() {
        while (!frames_.empty()) {
            if (chrono::steady_clock::now() >= deadline_) return false;
            const auto& frame = frames_.front();
            const ssize_t count = write(fd_, frame.data(), frame.size());
            if (count < 0 && errno == EINTR) continue;
            if (count < 0 && errno == EAGAIN) return true;
            if (count < 0 || static_cast<size_t>(count) != frame.size()) return false;
            frames_.pop_front();
            reset_deadline();
        }
        return true;
    }
    int fd() const { return frames_.empty() ? -1 : fd_; }
    int timeout_ms() const {
        if (frames_.empty()) return -1;
        const auto left = chrono::ceil<chrono::milliseconds>(deadline_ - chrono::steady_clock::now());
        return max(0, static_cast<int>(left.count()));
    }
private:
    void reset_deadline() { deadline_ = chrono::steady_clock::now() + kReplyTimeout; }
    int fd_;
    long limit_;
    deque<string> frames_;
    chrono::steady_clock::time_point deadline_{};
};

// One write, no waiting and no reaping. For use while a program runs.
void try_send(int fd, const string& frame) {
    const long limit = frame_limit(fd);
    if (limit > 0 && frame.size() < static_cast<size_t>(limit)) (void)!write(fd, frame.data(), frame.size());
}

// Report to the GUI on stdout. Drop the event if the GUI does not read.
void emit_event(const string& frame) {
    pollfd out{STDOUT_FILENO, POLLOUT, 0};
    if (poll(&out, 1, 0) == 1 && (out.revents & POLLOUT)) try_send(STDOUT_FILENO, frame);
}

// A final answer must not be dropped. Wait for a slow GUI to read stdout, but not for ever.
// A GUI that reads nothing for this long is broken. The caller then stops the Runner.
constexpr int kTerminalWaitMs = 5000;

bool emit_terminal(const string& frame) {
    const long limit = frame_limit(STDOUT_FILENO);
    if (limit <= 0 || frame.size() >= static_cast<size_t>(limit)) return false;
    pollfd out{STDOUT_FILENO, POLLOUT, 0};
    int ready;
    do ready = poll(&out, 1, kTerminalWaitMs);
    while (ready < 0 && errno == EINTR);
    if (ready != 1 || !(out.revents & POLLOUT)) return false;
    ssize_t count;
    do count = write(STDOUT_FILENO, frame.data(), frame.size());
    while (count < 0 && errno == EINTR);
    return count == static_cast<ssize_t>(frame.size());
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

// The ids that the Runner remembers only to ignore a repeated request. The oldest id leaves when
// the set is full, so a long session does not grow without bound.
constexpr size_t kRememberedIdLimit = 4096;

class RememberedIds {
public:
    bool insert(const string& id) {
        if (!ids_.insert(id).second) return false;
        order_.push_back(id);
        if (order_.size() > kRememberedIdLimit) {
            ids_.erase(order_.front());
            order_.pop_front();
        }
        return true;
    }
    size_t count(const string& id) const { return ids_.count(id); }
    void erase(const string& id) { ids_.erase(id); }  // the stale entry in order_ leaves later

private:
    set<string> ids_;
    deque<string> order_;
};

struct Submission {
    vector<string> request;
    Prepared program;
    int tl_ms;
    int ml_kb;
    map<int, string> tests;
};

class Runner {
public:
    Runner(const string& root, int directory, Replies& replies, RunnerSignals& signals,
           ResourceMonitor& monitor, JobPool& jobs)
        : root_(root), directory_(directory), replies_(replies), signals_(signals),
          monitor_(monitor), jobs_(jobs) {}

    bool stopping() const { return signals_.stopping(); }

    bool submit(vector<string> message) {
        if (message.size() != 6 || message[0] != "SUB" || !valid_id(message[1])) return true;
        const string id = message[1];
        const string language = message[2];
        const string& path = message[3];
        int tl_ms, ml_kb;
        if ((language != "c" && language != "cpp" && language != "python") ||
            !under(path, root_ + "/stage/" + id + "/") ||
            !positive(message[4], tl_ms) || !positive(message[5], ml_kb)) return true;

        // A repeated or conflicting SUB changes nothing. The first request stays valid.
        if (known(id)) return true;

        auto source = make_shared<Fd>(open_beneath(directory_, relative(path), O_RDONLY));
        // A symlink or escape attempt is hostile. Drop it without a reply.
        if (source->get() < 0 && (errno == ELOOP || errno == EXDEV)) return true;
        // Any other unusable source is an infrastructure error. Answer it, so the peer does not wait.
        if (source->get() < 0 || !regular(source->get())) {
            Submission failed{move(message), {}, tl_ms, ml_kb, {}};
            failed.program.internal_error = true;
            submissions_.emplace(id, move(failed));
            return replies_.push("COMPILED|" + id + "|IE|-\n");
        }
        submissions_.emplace(id, Submission{move(message), {}, tl_ms, ml_kb, {}});
        return jobs_.enqueue(id, [this, id, language, source](JobPool::Lane& lane) {
            bool cleanup_failed = false;
            Prepared program = prepare(id, language, source->get(), root_, nullptr, nullptr,
                [&](const RunSpec& spec) {
                    const auto result = execute_isolated(spec, monitor_, lane);
                    cleanup_failed = !result.group_clean;
                    if (cleanup_failed) jobs_.fail();
                    return result;
                });
            lane.publish([this, id, program = move(program), cleanup_failed]() mutable {
                if (cleanup_failed) return false;
                if (cancelled_.count(id)) {
                    retire(id, true);
                    if (cleanup_reported_.insert(id)) emit_event("CLEANUP|" + id + "|0|CLEANED|0|0\n");
                    return true;
                }
                const string bin = program.ok ? program.argv.back() : "-";
                const string status = program.ok ? "OK" : program.internal_error ? "IE" : "CE";
                submissions_.at(id).program = move(program);
                return replies_.push("COMPILED|" + id + "|" + status + "|" + bin + "\n");
            });
        });
    }

    bool run(const vector<string>& message) {
        int ordinal;
        if (message.size() != 4 || message[0] != "RUN" || !valid_id(message[1]) ||
            !positive(message[2], ordinal)) return true;
        const string& id = message[1];
        const auto found = submissions_.find(id);
        if (found == submissions_.end() || cancelled_.count(id)) return true;
        // A path outside tests/ gets IE, so the peer does not wait for a reply.
        if (!under(message[3], root_ + "/tests/")) return replies_.push("RES|" + id + "|" + message[2] + "|IE|0|0|-\n");
        Submission& sub = found->second;
        // The peer asked for a run that has no program. Answer IE, so it does not wait.
        if (!sub.program.ok) return replies_.push("RES|" + id + "|" + message[2] + "|IE|0|0|-\n");
        // A repeated or conflicting RUN changes nothing. The first request stays valid.
        if (!sub.tests.emplace(ordinal, message[3]).second) return true;

        return jobs_.enqueue(id, [this, message, ordinal, program = sub.program,
                                       tl_ms = sub.tl_ms, ml_kb = sub.ml_kb](JobPool::Lane& lane) {
            run_job(message, ordinal, program, tl_ms, ml_kb, lane);
        });
    }

    // GUI custom run: compile and run one program in one job. Frames go to stdout, not to the Checker.
    bool custom(const vector<string>& message) {
        const string& id = message[1];
        const string& language = message[2];
        const string stage = root_ + "/stage/" + id + "/";
        int tl_ms, ml_kb;
        if (!valid_id(id) || (language != "c" && language != "cpp" && language != "python") ||
            !under(message[3], stage) || !under(message[4], stage) ||
            !positive(message[5], tl_ms) || !positive(message[6], ml_kb)) return true;
        if (known(id)) return true;

        auto source = make_shared<Fd>(open_beneath(directory_, relative(message[3]), O_RDONLY));
        if (source->get() < 0 && (errno == ELOOP || errno == EXDEV)) return true;
        submissions_.emplace(id, Submission{message, {}, tl_ms, ml_kb, {}});
        if (source->get() < 0 || !regular(source->get())) {
            emit_event("CUSTOM_RESULT|" + id + "|IE|0|0|-\n");
            finish_custom(id);
            return true;
        }
        return jobs_.enqueue(id, [this, message, id, language, source, tl_ms, ml_kb](JobPool::Lane& lane) {
            bool cleanup_failed = false;
            Prepared program = prepare(id, language, source->get(), root_, nullptr, nullptr,
                [&](const RunSpec& spec) {
                    const auto result = execute_isolated(spec, monitor_, lane);
                    cleanup_failed = !result.group_clean;
                    if (cleanup_failed) jobs_.fail();
                    return result;
                });
            if (program.ok && !cleanup_failed && !lane.cancelled()) {
                // The compile worked. The GUI shows Running from here. A cancel drops the frame.
                lane.publish([this, id] {
                    if (!cancelled_.count(id)) emit_event("CUSTOM_COMPILED|" + id + "\n");
                    return true;
                });
                run_job({"RUN", id, "0", message[4]}, 0, program, tl_ms, ml_kb, lane, true);
                return;
            }
            lane.publish([this, id, program = move(program), cleanup_failed] {
                if (cleanup_failed) return false;
                if (cancelled_.count(id)) {
                    retire(id, true);
                    if (cleanup_reported_.insert(id)) emit_event("CLEANUP|" + id + "|0|CLEANED|0|0\n");
                    return true;
                }
                if (program.internal_error || program.diag_path.empty()) {
                    emit_event("CUSTOM_RESULT|" + id + "|IE|0|0|-\n");
                } else {
                    emit_event("CUSTOM_CE|" + id + "|" + program.diag_path + "\n");
                }
                finish_custom(id);
                return true;
            });
        });
    }

    bool control(const vector<string>& message) {
        if (message.size() == 7 && message[0] == "CUSTOM") return custom(message);
        if (message.size() != 3 || message[0] != "CANCEL" || !valid_id(message[1]) || !valid_id(message[2]))
            return true;
        const string& id = message[1];
        if (!cancelled_.insert(id)) return true;
        if (jobs_.cancel(id)) return true;
        if (submissions_.count(id) || finished_.count(id)) {
            retire(id, true);
            cleanup_reported_.insert(id);
            emit_event("CLEANUP|" + id + "|0|CLEANED|0|0\n");
        } else {
            cancelled_.erase(id);
            emit_event("CANCEL_ACK|" + id + "|" + message[2] + "|UNKNOWN\n");
        }
        return true;
    }

private:
    bool known(const string& id) const {
        return submissions_.count(id) || cancelled_.count(id) || finished_.count(id);
    }

    // Forgets the submission. A cancelled id stays in cancelled_, so a repeated request is ignored.
    // The workspace of a cancelled job goes too: the Contest cancels a judged submission when it
    // has read the last RES, and no job runs for the id at this point. Removal is best effort.
    void retire(const string& id, bool remove_workspace) {
        submissions_.erase(id);
        if (!remove_workspace) return;
        error_code ignored;
        filesystem::remove_all(root_ + "/run/" + id, ignored);
    }

    // A custom run is one job. The GUI owns its files after the last frame.
    void finish_custom(const string& id) {
        submissions_.erase(id);
        finished_.insert(id);
    }

    void run_job(const vector<string>& message, int ordinal, const Prepared& program,
                 int tl_ms, int ml_kb, JobPool::Lane& lane, bool custom = false) {
        // A custom run answers on stdout. A judged run answers the Checker.
        const auto deliver = [this, custom](const string& frame) {
            return custom ? emit_terminal(frame) : replies_.push(frame);
        };
        const string key = message[1] + "|" + message[2];
        const string name = "output-" + to_string(ordinal);
        string path = program.dir + "/" + name;
        Fd input(open_beneath(directory_, relative(message[3]), O_RDONLY));
        Fd workspace(open_beneath(directory_, relative(program.dir), O_DIRECTORY));
        RunResult result{"IE", 0, 0};
        string terminal_cleanup;
        if (regular(input.get()) && workspace.get() >= 0) {
            Fd output(open_beneath(workspace.get(), name.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0600));
            if (output.get() >= 0) {
                RunSpec spec{program.argv, program.dir, "", "", "", tl_ms, ml_kb};
                spec.input_fd = input.get();
                spec.output_fd = output.get();
                spec.enforce_wall_limit = true;
                spec.report_output_limit = custom;
                spec.on_limit = [&](const char* verdict) {
                    lane.publish([this, deliver, id = message[1], frame = "LIMIT|" + key + "|" + verdict + "\n"] {
                        return cancelled_.count(id) || deliver(frame);
                    });
                };
                spec.on_cleanup = [&](const char* phase, int reaped, int remaining) {
                    const string frame = "CLEANUP|" + key + "|" + phase + "|" + to_string(reaped) +
                                         "|" + to_string(remaining) + "\n";
                    if (string_view(phase) == "TERMINATING") {
                        lane.publish([frame] { emit_event(frame); return true; });
                    } else {
                        terminal_cleanup = frame;
                    }
                };
                result = execute_isolated(spec, monitor_, lane);
                if (!result.group_clean) jobs_.fail();
                Fd published(open_beneath(directory_, relative(path), O_PATH));
                if (!same_file(output.get(), published.get())) result.exit = "IE";
                if (output.reset() != 0) result.exit = "IE";
                if (result.exit == "IE" || result.cancelled || lane.cancelled())
                    unlinkat(workspace.get(), name.c_str(), 0);
            }
        }
        if (result.exit == "IE") path = "-";
        lane.publish([this, deliver, custom, id = message[1], key, path, result,
                      terminal_cleanup = move(terminal_cleanup)] {
            if (!result.group_clean) return false;
            if (result.cancelled) {
                retire(id, true);
                if (cleanup_reported_.insert(id) && !terminal_cleanup.empty() && !emit_terminal(terminal_cleanup))
                    return false;
                return true;
            }
            if (cancelled_.count(id)) {
                retire(id, true);  // removes the output file with the workspace
                if (cleanup_reported_.insert(id) &&
                    !emit_terminal("CLEANUP|" + key + "|CLEANED|" + to_string(result.reaped) + "|0\n"))
                    return false;
                return true;
            }
            const string tail = "|" + result.exit + "|" + to_string(result.cpu_ms) + "|" +
                                to_string(result.peak_kb) + "|" + path + "\n";
            const bool delivered = deliver(custom ? "CUSTOM_RESULT|" + id + tail : "RES|" + key + tail);
            if (custom) finish_custom(id);
            return delivered;
        });
    }

    const char* relative(const string& path) const { return path.c_str() + root_.size() + 1; }

    const string& root_;
    int directory_;
    Replies& replies_;
    RunnerSignals& signals_;
    ResourceMonitor& monitor_;
    JobPool& jobs_;
    map<string, Submission> submissions_;
    RememberedIds cancelled_;   // ids that were cancelled, kept to ignore repeats
    RememberedIds cleanup_reported_;
    RememberedIds finished_;    // custom runs that sent their last frame
};

struct Inbound {
    explicit Inbound(int fd) : limit(frame_limit(fd)) {}
    long limit;
    string tail;
    bool discard = false;

    // channel 0: Contest SUB, 1: Checker RUN, 2: GUI control.
    bool read_frames(int fd, Runner& runner, int channel) {
        char bytes[kFrameLimitBytes];
        const ssize_t count = read(fd, bytes, sizeof bytes);
        if (count <= 0) return count < 0 && (errno == EINTR || errno == EAGAIN);
        for (ssize_t i = 0; i < count; ++i) {
            if (runner.stopping()) return true;
            const char byte = bytes[i];
            if (byte == '\n') {
                if (!discard && !tail.empty()) {
                    auto message = fields(tail);
                    const bool ok = channel == 0 ? runner.submit(move(message))
                                : channel == 1 ? runner.run(message) : runner.control(message);
                    if (!ok) return false;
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

// A launcher can lower the soft descriptor limit under the poll set of the Runner. Move it up to the
// hard limit. Return false if nothing changed.
bool raise_descriptor_limit() {
    rlimit limit{};
    if (getrlimit(RLIMIT_NOFILE, &limit) != 0 || limit.rlim_cur >= limit.rlim_max) return false;
    limit.rlim_cur = limit.rlim_max;
    return setrlimit(RLIMIT_NOFILE, &limit) == 0;
}

bool serve(const string& root, const string& session, RunnerSignals& signals,
           ResourceMonitor& monitor, JobPool& jobs) {
    if (!valid_path(root)) return false;
    Fd directory(open(root.c_str(), O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW));
    struct stat info{};
    if (directory.get() < 0 || fstat(directory.get(), &info) != 0 ||
        info.st_uid != getuid() || (info.st_mode & 077) != 0) return false;
    Fd contest(open_fifo(directory.get(), "contest_to_runner.fifo"));
    Fd checker(open_fifo(directory.get(), "checker_to_runner.fifo"));
    Fd replies(open_fifo(directory.get(), "runner_to_checker.fifo"));
    if (contest.get() < 0 || checker.get() < 0 || replies.get() < 0) return false;

    Replies outbound(replies.get());
    Runner runner(root, directory.get(), outbound, signals, monitor, jobs);
    Inbound inputs[]{Inbound(contest.get()), Inbound(checker.get())};
    if (inputs[0].limit <= 0 || inputs[1].limit <= 0) return false;
    // The GUI sends commands on stdin when the Runner is its QProcess child. Other stdin is ignored.
    struct stat stdin_info{};
    Inbound control_input(STDIN_FILENO);
    bool control_open = fstat(STDIN_FILENO, &stdin_info) == 0 && S_ISFIFO(stdin_info.st_mode) &&
                        control_input.limit > 0;
    if (!session.empty() && !signals.stopping()) emit_event("READY|" + session + "\n");
    // Stop when the parent process ends. The Runner is a service of its parent, such as the GUI.
    // A pidfd reports the end of the whole process, not of the thread that started the Runner.
    const pid_t parent = getppid();
    Fd parent_exit(parent > 1 ? static_cast<int>(syscall(SYS_pidfd_open, parent, 0)) : -1);
    bool healthy = true, closing = false;
    bool orphaned = parent > 1 && (parent_exit.get() < 0 || getppid() != parent);
    const auto stop_wanted = [&] { return !healthy || signals.stopping() || orphaned; };
    for (;;) {
        if (jobs.failed()) healthy = false;
        if (!closing && stop_wanted()) {
            jobs.stop();
            closing = true;
        }
        jobs.reap_requests();
        for (auto& event : jobs.take_events()) {
            if (!closing && !stop_wanted()) healthy = event();
        }
        if (closing && jobs.idle()) return healthy && !jobs.failed();
        if (!closing && stop_wanted()) continue;
        if (!closing && !outbound.flush()) {
            healthy = false;
            continue;
        }

        // Stop reading requests while the queue is full. The writers then wait in the FIFO.
        const bool saturated = jobs.queued() >= kQueueLimit;
        pollfd channels[]{{closing || saturated ? -1 : contest.get(), POLLIN, 0},
                          {closing || saturated ? -1 : checker.get(), POLLIN, 0},
                          {signals.fd(), POLLIN, 0},
                          {!closing && control_open ? STDIN_FILENO : -1, POLLIN, 0},
                          {jobs.fd(), POLLIN, 0}, {closing ? -1 : outbound.fd(), POLLOUT, 0},
                          {closing ? -1 : parent_exit.get(), POLLIN, 0}};
        const int ready = poll(channels, 7, closing ? -1 : outbound.timeout_ms());
        if (ready < 0 && errno == EINTR) continue;
        // poll gives EINVAL when its set is larger than the descriptor limit. Raise the soft limit.
        if (ready < 0 && errno == EINVAL && raise_descriptor_limit()) continue;
        if (ready < 0) {
            healthy = false;
            continue;
        }
        if (channels[4].revents & POLLIN) jobs.drain();
        if (channels[2].revents & POLLIN) {
            if (!signals.drain()) healthy = false;
            jobs.notify_children();
        }
        for (int index : {0, 1, 2, 4, 5}) {
            if (channels[index].revents & (POLLERR | POLLHUP | POLLNVAL)) healthy = false;
        }
        if (channels[6].revents & POLLIN) orphaned = true;
        if (closing || stop_wanted()) continue;
        if (channels[3].revents & (POLLIN | POLLHUP | POLLERR | POLLNVAL))
            control_open = control_input.read_frames(STDIN_FILENO, runner, 2);
        for (int i = 0; i < 2 && !stop_wanted(); ++i) {
            if (channels[i].revents & POLLIN)
                healthy = inputs[i].read_frames(channels[i].fd, runner, i);
        }
    }
}

bool run_service(const string& root, const string& session) {
    sigset_t signals_to_dispatch;
    sigemptyset(&signals_to_dispatch);
    sigaddset(&signals_to_dispatch, SIGINT);
    sigaddset(&signals_to_dispatch, SIGCHLD);
    if (pthread_sigmask(SIG_BLOCK, &signals_to_dispatch, nullptr) != 0) return false;
    struct sigaction pipe_action{};
    pipe_action.sa_handler = SIG_IGN;
    sigemptyset(&pipe_action.sa_mask);
    if (sigaction(SIGPIPE, &pipe_action, nullptr) != 0) return false;
    // If a helper crashes, retain its orphans for cleanup after all jobs stop.
    if (prctl(PR_SET_CHILD_SUBREAPER, 1, 0, 0, 0) != 0) return false;

    // Without a jail, a judged program can signal the Runner. Set SHARUNNER_REQUIRE_JAIL=1 to refuse that.
    if (jail_available()) {
        fputs("Runner: process isolation is on (user and PID namespace).\n", stderr);
    } else {
        fputs("Runner: WARNING: process isolation is off. Judged programs can signal the Runner.\n", stderr);
        if (getenv("SHARUNNER_REQUIRE_JAIL")) return false;
    }

    ResourceMonitor monitor;
    JobPool jobs;
    if (!monitor.start() || !jobs.start()) return false;
    bool stopped = false;
    try {
        thread dispatcher([&] {
            pthread_setname_np(pthread_self(), "sha-dispatch");
            RunnerSignals signals;
            if (signals.start()) {
                stopped = serve(root, session, signals, monitor, jobs);
                if (!clean_adopted_children()) stopped = false;
            }
        });
        dispatcher.join();
    } catch (const system_error&) {
        return false;
    }
    return stopped;
}

}  // namespace

int main(int argc, char* argv[]) {
    signal(SIGPIPE, SIG_IGN);  // First, so an early broken pipe cannot kill the Runner.
    signal(SIGXFSZ, SIG_IGN);  // A file limit of the launcher gives EFBIG, not a signal. A program gets SIG_DFL again.
    if (getuid() == 0 || geteuid() == 0) {
        fputs("Runner requires an unprivileged user.\n", stderr);
        return 1;
    }
    if (argc > 1 && string_view(argv[1]) == "--execution-host") return execution_host(argc - 2, argv + 2);
    if (argc > 3) {
        fputs("Usage: sharunner-runner [session-root [session]]\n", stderr);
        return 2;
    }
    const string root = argc >= 2 ? argv[1] : "/tmp/sharunner";
    const string session = argc == 3 ? argv[2] : "";
    if (argc == 3 && !valid_id(session)) {
        fputs("Runner: invalid session token.\n", stderr);
        return 2;
    }
    if (run_service(root, session)) {
        if (!session.empty()) emit_event("STOPPED|" + session + "\n");
        return 0;
    }
    fputs("Runner IPC session failed (IE).\n", stderr);
    return 1;
}
