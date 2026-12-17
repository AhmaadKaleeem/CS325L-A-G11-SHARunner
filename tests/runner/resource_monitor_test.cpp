#undef NDEBUG
#include "runner/resource_monitor.hpp"

#include <poll.h>
#include <unistd.h>

#include <cassert>
#include <cstdio>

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
    pollfd channel{monitor.fd(), POLLIN, 0};
    assert(poll(&channel, 1, 1000) == 1 && (channel.revents & POLLIN));
    assert(monitor.drain() && monitor.expired());
    const auto finished = ResourceMonitor::Clock::now();
    assert(finished >= deadline);
    assert(monitor.peak_kb() >= 3 * 1024);
    printf("M4: sampled %ld KiB; deadline woke the dispatcher after %lld ms\n",
           monitor.peak_kb(),
           static_cast<long long>(chrono::duration_cast<chrono::milliseconds>(finished - started).count()));

    monitor.unwatch();
    monitor.watch(getpid(), ResourceMonitor::Clock::time_point::max());
    assert(!monitor.expired() && poll(&channel, 1, 75) == 0);
}
