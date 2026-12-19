#undef NDEBUG
#include "runner/resource_monitor.hpp"

#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cassert>
#include <cstdio>
#include <vector>

using namespace std;

int main() {
    constexpr size_t kWorkingSetBytes = 4 * 1024 * 1024;
    static volatile char working_set[kWorkingSetBytes];
    for (size_t i = 0; i < kWorkingSetBytes; ++i) working_set[i] = 1;
    assert(working_set[0] == 1);

    ResourceMonitor monitor;
    assert(monitor.start());
    const auto started = ResourceMonitor::Clock::now();
    const auto deadline = started + chrono::milliseconds(200);
    monitor.watch(getpid(), deadline);
    monitor.watch(getpid(), deadline + chrono::milliseconds(250), 0, 1);
    pollfd channel{monitor.fd(), POLLIN, 0};
    assert(poll(&channel, 1, 1000) == 1 && (channel.revents & POLLIN));
    assert(monitor.drain() && monitor.expired());
    const auto finished = ResourceMonitor::Clock::now();
    assert(finished >= deadline);
    assert(monitor.peak_kb() >= 3 * 1024);
    pollfd other{monitor.fd(1), POLLIN, 0};
    assert(!monitor.expired(1) && poll(&other, 1, 0) == 0);
    printf("M4: sampled %ld KiB; deadline woke the dispatcher after %lld ms\n",
           monitor.peak_kb(),
           static_cast<long long>(chrono::duration_cast<chrono::milliseconds>(finished - started).count()));

    monitor.unwatch();
    monitor.watch(getpid(), ResourceMonitor::Clock::time_point::max());
    assert(!monitor.expired() && poll(&channel, 1, 75) == 0);
    assert(poll(&other, 1, 1000) == 1 && (other.revents & POLLIN));
    assert(monitor.drain(1) && monitor.expired(1) && monitor.peak_kb(1) >= 3 * 1024);
    assert(!monitor.expired());

    // A process with many children: the list in /proc is longer than one 4096-byte read, and the
    // count is far above the old cap of 256. All of them must be read.
    constexpr int kChildCount = 900;
    vector<pid_t> children;
    for (int i = 0; i < kChildCount; ++i) {
        const pid_t pid = fork();
        if (pid == 0) {
            pause();
            _exit(0);
        }
        assert(pid > 0);
        children.push_back(pid);
    }
    {
        const int self = open("/proc/self", O_RDONLY | O_DIRECTORY);
        assert(self >= 0);
        const TreeUse use = read_tree_use(self);
        close(self);
        assert(use.descendants == kChildCount);
    }
    for (const pid_t pid : children) kill(pid, SIGKILL);
    for (const pid_t pid : children) waitpid(pid, nullptr, 0);
}
