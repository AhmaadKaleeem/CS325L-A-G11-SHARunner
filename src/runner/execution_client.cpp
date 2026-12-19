#include "runner/execution_client.hpp"

#include "runner/execution_host.hpp"
#include "runner/fd.hpp"
#include "runner/resource_monitor.hpp"

#include <fcntl.h>
#include <signal.h>
#include <poll.h>
#include <spawn.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <optional>
#include <string>
#include <thread>
#include <vector>

using namespace std;

namespace {

int move_for_spawn(int fd) {
    return fd < 0 ? -1 : fcntl(fd, F_DUPFD_CLOEXEC, 6);
}

bool launch(pid_t& pid, int socket, const RunSpec& spec) {
    Fd control(move_for_spawn(socket));
    Fd input(move_for_spawn(spec.input_fd));
    Fd output(move_for_spawn(spec.output_fd));
    if (control.get() < 0 || (spec.input_fd >= 0 && input.get() < 0) ||
        (spec.output_fd >= 0 && output.get() < 0))
        return false;

    vector<string> arguments{"sharunner-runner", "--execution-host", spec.dir, spec.in_path,
                             spec.out_path, spec.err_path, to_string(spec.tl_ms),
                             to_string(spec.ml_kb), spec.skip_task_limit ? "1" : "0",
                             input.get() >= 0 ? "1" : "0", output.get() >= 0 ? "1" : "0",
                             spec.report_output_limit ? "1" : "0"};
    arguments.insert(arguments.end(), spec.argv.begin(), spec.argv.end());
    vector<char*> argv;
    for (auto& argument : arguments) argv.push_back(argument.data());
    argv.push_back(nullptr);

    posix_spawn_file_actions_t actions;
    if (posix_spawn_file_actions_init(&actions) != 0) return false;
    const bool configured = posix_spawn_file_actions_adddup2(&actions, control.get(), 3) == 0 &&
                            (input.get() < 0 || posix_spawn_file_actions_adddup2(&actions, input.get(), 4) == 0) &&
                            (output.get() < 0 || posix_spawn_file_actions_adddup2(&actions, output.get(), 5) == 0);
    const bool launched = configured && posix_spawn(&pid, "/proc/self/exe", &actions, nullptr,
                                                     argv.data(), environ) == 0;
    posix_spawn_file_actions_destroy(&actions);
    return launched;
}

void send_command(int fd, char command) {
    ssize_t sent;
    do sent = send(fd, &command, 1, MSG_NOSIGNAL | MSG_DONTWAIT);
    while (sent < 0 && errno == EINTR);
    // A host can finish while the command is in flight. Keep reading its result.
    if (sent != 1 && errno != EPIPE && errno != ECONNRESET) shutdown(fd, SHUT_WR);
}

// A host that ignores a stop command must not hold an execution slot for ever.
constexpr chrono::seconds kHostStopGrace{5};

// Waits for the host to exit. After the grace time it is killed, which also ends its PID namespace.
bool reap_host(JobPool::Lane& lane, pid_t host, int* status) {
    const auto give_up = chrono::steady_clock::now() + kHostStopGrace;
    for (;;) {
        const pid_t reaped = lane.wait_child(host, status, WNOHANG, nullptr);
        if (reaped == host) return true;
        if (reaped < 0) return false;
        if (chrono::steady_clock::now() >= give_up) break;
        this_thread::sleep_for(chrono::milliseconds(10));
    }
    kill(host, SIGKILL);
    return lane.wait_child(host, status, 0, nullptr) == host;
}

}  // namespace

RunResult execute_isolated(const RunSpec& spec, ResourceMonitor& monitor, JobPool::Lane& lane) {
    const RunResult failed{"IE", 0, 0};
    if (lane.cancelled()) {
        if (spec.on_cleanup) spec.on_cleanup("CLEANED", 0, 0);
        RunResult cancelled = failed;
        cancelled.cancelled = true;
        return cancelled;
    }
    if (spec.argv.empty() || lane.stopping()) return failed;

    int sockets[2];
    if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, sockets) != 0) return failed;
    Fd client(sockets[0]), host(sockets[1]);
    const auto started_at = ResourceMonitor::Clock::now();
    pid_t supervisor = 0;
    if (!launch(supervisor, host.get(), spec)) return failed;
    host.reset();

    const auto slot = lane.index();
    bool watching = false;
    bool cancel_sent = false;
    bool memory_sent = false;
    bool deadline_sent = false;
    bool completed = false;
    bool reset_seen = false;
    // Set when the host was told to stop. It must answer before this time.
    optional<chrono::steady_clock::time_point> stop_by;
    const auto asked_to_stop = [&] { stop_by = chrono::steady_clock::now() + kHostStopGrace; };
    RunResult result = failed;
    try {
        while (!completed) {
            if (!cancel_sent && (lane.stopping() || lane.cancelled())) {
                send_command(client.get(), 'C');
                cancel_sent = true;
                asked_to_stop();
            }
            if (!memory_sent && watching && monitor.over_memory(slot)) {
                send_command(client.get(), 'M');
                memory_sent = true;
                asked_to_stop();
            }
            if (!memory_sent && !deadline_sent && watching && monitor.expired(slot)) {
                send_command(client.get(), 'T');
                deadline_sent = true;
                asked_to_stop();
            }

            pollfd channels[]{{client.get(), POLLIN, 0}, {lane.fd(), POLLIN, 0},
                              {watching ? monitor.fd(slot) : -1, POLLIN, 0}};
            int wait_ms = -1;
            if (stop_by) {
                const auto left = chrono::ceil<chrono::milliseconds>(*stop_by - chrono::steady_clock::now());
                wait_ms = max(0, static_cast<int>(left.count()));
            }
            const int ready = poll(channels, 3, wait_ms);
            if (ready == 0 && stop_by && chrono::steady_clock::now() >= *stop_by) break;  // host did not answer
            if (ready < 0 && errno == EINTR) continue;
            if (ready < 0 || ((channels[1].revents | channels[2].revents) & (POLLERR | POLLNVAL)) ||
                (channels[0].revents & POLLNVAL)) break;
            if (channels[1].revents & POLLIN) lane.drain();
            if ((channels[2].revents & POLLIN) && !monitor.drain(slot)) break;
            if (!(channels[0].revents & (POLLIN | POLLHUP | POLLERR))) continue;

            // A host can exit with a command unread. The socket then reports ECONNRESET once,
            // before it returns the result that the host already sent. Read until the socket is empty.
            HostEvent event{};
            const auto received = recv(client.get(), &event, sizeof event, MSG_TRUNC | MSG_DONTWAIT);
            if (received < 0 && errno == EINTR) continue;
            if (received < 0 && errno == ECONNRESET && !reset_seen) {
                reset_seen = true;
                continue;
            }
            if (received != sizeof event || !memchr(event.text, '\0', sizeof event.text)) break;
            if (event.kind == HostEvent::started && !watching && event.pid > 0) {
                monitor.watch(event.pid, started_at + chrono::milliseconds(wall_limit_ms(spec.tl_ms)), spec.ml_kb, slot,
                              spec.tl_ms);
                watching = true;
            } else if (event.kind == HostEvent::limit) {
                if (spec.on_limit) spec.on_limit(event.text);
            } else if (event.kind == HostEvent::cleanup) {
                if (spec.on_cleanup) spec.on_cleanup(event.text, event.reaped, event.remaining);
            } else if (event.kind == HostEvent::done) {
                result = {event.text, event.cpu_ms, event.peak_kb, event.group_clean,
                          event.cancelled, event.reaped, event.remaining};
                completed = true;
            } else {
                break;
            }
        }
    } catch (...) {
        // Closing the control socket requests cleanup in the host.
    }
    if (watching) {
        // An IE result carries no metrics, as in the direct path.
        if (result.exit != "IE") result.peak_kb = max(result.peak_kb, monitor.peak_kb(slot));
        monitor.unwatch(slot);
    }
    client.reset();
    int status = 0;
    const bool reaped = reap_host(lane, supervisor, &status);
    if (!completed || !reaped || !WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        result = failed;
        result.group_clean = !watching && reaped && WIFEXITED(status);
    } else if (!result.cancelled && result.exit != "IE" && result.exit != "TLE" &&
               result.peak_kb > spec.ml_kb) {
        result.exit = "MLE";
    }
    return result;
}
