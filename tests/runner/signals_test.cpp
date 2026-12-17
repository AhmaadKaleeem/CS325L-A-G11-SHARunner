#undef NDEBUG
#include "runner/signals.hpp"

#include <poll.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cassert>
#include <cerrno>
#include <cstdio>
#include <map>
#include <vector>

using namespace std;

int main() {
    RunnerSignals signals;
    assert(signals.start());

    const pid_t stopped = fork();
    assert(stopped >= 0);
    if (stopped == 0) {
        constexpr size_t kWorkingSetBytes = 2 * 1024 * 1024;
        static volatile char working_set[kWorkingSetBytes];
        for (size_t i = 0; i < kWorkingSetBytes; ++i) working_set[i] = 1;
        raise(SIGSTOP);
        _exit(working_set[0] - 1);
    }
    siginfo_t state{};
    // Observe the stop without consuming it or reaping the child.
    assert(waitid(P_PID, stopped, &state, WSTOPPED | WNOWAIT) == 0);
    assert(state.si_code == CLD_STOPPED);
    pollfd wake{signals.fd(), POLLIN, 0};
    assert(poll(&wake, 1, 50) == 0);
    assert(kill(stopped, SIGCONT) == 0);

    constexpr int kBurstSize = 24;
    int barrier[2];
    assert(pipe(barrier) == 0);
    map<pid_t, int> expected{{stopped, 0}};
    for (int i = 1; i <= kBurstSize; ++i) {
        const pid_t pid = fork();
        assert(pid >= 0);
        if (pid == 0) {
            close(barrier[1]);
            char byte;
            ssize_t result;
            do result = read(barrier[0], &byte, 1);
            while (result < 0 && errno == EINTR);
            _exit(result == 0 ? i : 127);
        }
        expected.emplace(pid, i);
    }
    close(barrier[0]);
    close(barrier[1]);

    while (!expected.empty()) {
        int ready;
        do ready = poll(&wake, 1, 2000);
        while (ready < 0 && errno == EINTR);
        assert(ready == 1 && (wake.revents & POLLIN));
        vector<ChildExit> exits;
        assert(signals.reap(exits));
        for (const auto& exit : exits) {
            const auto match = expected.find(exit.pid);
            assert(match != expected.end());  // Counts each PID once.
            assert(WIFEXITED(exit.status) && WEXITSTATUS(exit.status) == match->second);
            if (exit.pid == stopped) assert(exit.usage.ru_maxrss >= 1024);
            expected.erase(match);
        }
    }

    vector<ChildExit> remaining;
    assert(signals.reap(remaining) && remaining.empty());
    assert(waitpid(-1, nullptr, WNOHANG) == -1 && errno == ECHILD);
    printf("M3: collected %d child exits once each. A child stop did not wake the dispatcher.\n",
           kBurstSize + 1);

    assert(raise(SIGINT) == 0);
    assert(signals.stopping());
    assert(poll(&wake, 1, 100) == 1 && (wake.revents & POLLIN));
}
