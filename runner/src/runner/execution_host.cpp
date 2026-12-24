#include "runner/execution_host.hpp"
#include "runner/execute.hpp"
#include "runner/jail.hpp"
#include "runner/signals.hpp"

#include <fcntl.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cerrno>
#include <charconv>
#include <cstdio>
#include <string_view>

using namespace std;

namespace {

constexpr int kControlFd = 3;
constexpr int kInputFd = 4;
constexpr int kOutputFd = 5;
constexpr int kJobArgv = 10;

bool positive_number(const char* text, long& limit) {
    const string_view value(text);
    const auto* end = value.data() + value.size();
    const auto result = from_chars(value.data(), end, limit);
    return result.ec == errc{} && result.ptr == end && limit > 0;
}

bool flag(const char* text, bool& enabled) {
    const string_view value(text);
    if (value != "0" && value != "1") return false;
    enabled = value == "1";
    return true;
}

bool send_event(const HostEvent& event) {
    ssize_t count;
    do count = send(kControlFd, &event, sizeof event, MSG_NOSIGNAL | MSG_DONTWAIT);
    while (count < 0 && errno == EINTR);
    return count == sizeof event;
}

void describe(HostEvent& event, const char* text) {
    snprintf(event.text, sizeof event.text, "%s", text);
}

bool close_on_exec(int fd) {
    return fcntl(fd, F_SETFD, FD_CLOEXEC) == 0;
}

}  // namespace

int execution_host(int argc, char** argv) {
    if (argc <= kJobArgv || !close_on_exec(kControlFd)) return 1;
    if (signal(SIGPIPE, SIG_DFL) == SIG_ERR) return 1;

    RunSpec spec{};
    bool input, output;
    if (!positive_number(argv[4], spec.tl_ms) || !positive_number(argv[5], spec.ml_kb) ||
        !flag(argv[6], spec.skip_task_limit) || !flag(argv[7], input) || !flag(argv[8], output) ||
        !flag(argv[9], spec.report_output_limit) ||
        (input && !close_on_exec(kInputFd)) || (output && !close_on_exec(kOutputFd))) return 1;
    spec.dir = argv[0];
    spec.in_path = argv[1];
    spec.out_path = argv[2];
    spec.err_path = argv[3];
    spec.input_fd = input ? kInputFd : -1;
    spec.output_fd = output ? kOutputFd : -1;
    spec.argv.assign(argv + kJobArgv, argv + argc);
    spec.enforce_wall_limit = true;
    spec.stop_with_supervisor = true;

    // The program must not signal this helper or the Runner. Without a jail the Runner reports it at start.
    spec.jailed = enter_jail();

    RunnerSignals signals;
    if (prctl(PR_SET_CHILD_SUBREAPER, 1, 0, 0, 0) != 0 || !signals.start()) return 1;

    bool cancel = false;
    bool over_memory = false;
    bool expired = false;
    spec.cancel = &cancel;
    spec.external_memory = &over_memory;
    spec.external_time = &expired;
    spec.control_fd = kControlFd;
    spec.on_control = [&] {
        char request;
        ssize_t count;
        do count = recv(kControlFd, &request, sizeof request, MSG_DONTWAIT);
        while (count < 0 && errno == EINTR);
        if (count == 1) {
            if (request == 'C' || request == 'S') cancel = true;
            if (request == 'M') over_memory = true;
            if (request == 'T') expired = true;
        }
        if (count == 0 || (count < 0 && errno != EAGAIN)) {
            cancel = true;
            return false;
        }
        return true;
    };
    spec.on_started = [](pid_t pid) {
        HostEvent event{HostEvent::started};
        event.pid = pid;
        send_event(event);
    };
    spec.on_limit = [](const char* verdict) {
        HostEvent event{HostEvent::limit};
        describe(event, verdict);
        send_event(event);
    };
    spec.on_cleanup = [](const char* phase, int reaped, int remaining) {
        HostEvent event{HostEvent::cleanup};
        event.reaped = reaped;
        event.remaining = remaining;
        describe(event, phase);
        send_event(event);
    };

    const auto result = execute(spec, &signals);
    HostEvent event{HostEvent::done};
    event.reaped = result.reaped;
    event.remaining = result.remaining;
    event.cpu_ms = result.cpu_ms;
    event.peak_kb = result.peak_kb;
    event.group_clean = result.group_clean;
    event.cancelled = result.cancelled;
    describe(event, result.exit.c_str());
    return send_event(event) ? 0 : 1;
}
