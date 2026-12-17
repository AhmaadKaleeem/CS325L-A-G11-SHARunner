#include "runner/resource_monitor.hpp"

#include <fcntl.h>
#include <poll.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <charconv>
#include <string>
#include <string_view>

using namespace std;

namespace {

constexpr size_t kMonitorStackBytes = 256 * 1024;
constexpr chrono::milliseconds kSampleInterval{50};

long read_rss(int process_fd) {
    Fd status(openat(process_fd, "status", O_RDONLY | O_CLOEXEC));
    if (status.get() < 0) return 0;

    char bytes[4096];
    size_t length = 0;
    while (length < sizeof bytes) {
        const ssize_t count = read(status.get(), bytes + length, sizeof bytes - length);
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) break;
        length += static_cast<size_t>(count);
    }
    const string_view contents(bytes, length);
    constexpr string_view label = "\nVmRSS:";
    const size_t field = contents.find(label);
    if (field == string_view::npos) return 0;
    const char* value = bytes + field + label.size();
    const char* end = bytes + length;
    while (value < end && (*value == ' ' || *value == '\t')) ++value;
    long rss_kb = 0;
    if (from_chars(value, end, rss_kb).ec != errc{}) return 0;
    return rss_kb;
}

void wake_dispatcher(int fd) {
    const char byte = 1;
    ssize_t count;
    // A full pipe already has a pending wakeup.
    do count = write(fd, &byte, 1);
    while (count < 0 && errno == EINTR);
}

}  // namespace

ResourceMonitor::~ResourceMonitor() {
    if (!started_) return;
    {
        lock_guard lock(mutex_);
        stopping_ = true;
    }
    changed_.notify_one();
    pthread_join(worker_, nullptr);
}

bool ResourceMonitor::start() {
    if (started_) return false;
    for (auto& watch : watches_) {
        int ends[2];
        if (pipe2(ends, O_NONBLOCK | O_CLOEXEC) != 0) return false;
        watch.read_end.reset(ends[0]);
        watch.write_end.reset(ends[1]);
    }

    pthread_attr_t attributes;
    if (pthread_attr_init(&attributes) != 0) return false;
    started_ = pthread_attr_setstacksize(&attributes, kMonitorStackBytes) == 0 &&
               pthread_create(&worker_, &attributes, run, this) == 0;
    pthread_attr_destroy(&attributes);
    return started_;
}

void ResourceMonitor::watch(pid_t pid, Clock::time_point deadline, long limit_kb, size_t slot) {
    const auto path = "/proc/" + to_string(pid);
    const int process = open(path.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    const int process_exit = syscall(SYS_pidfd_open, pid, 0);
    lock_guard lock(mutex_);
    auto& watch = watches_[slot];
    ++watch.generation;
    watch.process.reset(process);
    watch.process_exit.reset(process_exit);
    watch.deadline = deadline;
    watch.next_sample = Clock::now() + kSampleInterval;
    watch.peak_kb = 0;
    watch.limit_kb = limit_kb;
    watch.over_memory = false;
    watch.expired = false;
    watch.watching = true;
    drain(slot);
    changed_.notify_one();
}

void ResourceMonitor::unwatch(size_t slot) {
    lock_guard lock(mutex_);
    auto& watch = watches_[slot];
    ++watch.generation;
    watch.process.reset();
    watch.process_exit.reset();
    watch.watching = false;
    watch.expired = false;
    watch.over_memory = false;
    drain(slot);
    changed_.notify_one();
}

bool ResourceMonitor::drain(size_t slot) {
    char bytes[64];
    for (;;) {
        const ssize_t count = read(fd(slot), bytes, sizeof bytes);
        if (count > 0 || (count < 0 && errno == EINTR)) continue;
        return count < 0 && errno == EAGAIN;
    }
}

bool ResourceMonitor::expired(size_t slot) const {
    lock_guard lock(mutex_);
    return watches_[slot].expired;
}

bool ResourceMonitor::over_memory(size_t slot) const {
    lock_guard lock(mutex_);
    return watches_[slot].over_memory;
}

long ResourceMonitor::peak_kb(size_t slot) const {
    lock_guard lock(mutex_);
    return watches_[slot].peak_kb;
}

void* ResourceMonitor::run(void* self) {
    pthread_setname_np(pthread_self(), "sha-monitor");
    static_cast<ResourceMonitor*>(self)->monitor();
    return nullptr;
}

void ResourceMonitor::monitor() {
    unique_lock lock(mutex_);
    while (!stopping_) {
        auto next_event = Clock::time_point::max();
        Watch* sample = nullptr;
        const auto now = Clock::now();
        for (auto& watch : watches_) {
            if (!watch.watching) continue;
            if (now >= watch.deadline) {
                pollfd exit{watch.process_exit.get(), POLLIN, 0};
                const int ready = poll(&exit, 1, 0);
                if (exit.fd >= 0 && ready == 0) {
                    watch.expired = true;
                    wake_dispatcher(watch.write_end.get());
                }
                // The dispatcher has its own deadline if the exit probe fails.
                watch.deadline = Clock::time_point::max();
            }
            next_event = min(next_event, min(watch.deadline, watch.next_sample));
            if (now >= watch.next_sample && (!sample || watch.next_sample < sample->next_sample))
                sample = &watch;
        }
        if (!sample) {
            if (next_event == Clock::time_point::max()) changed_.wait(lock);
            else changed_.wait_until(lock, next_event);
            continue;
        }

        // Keep the watched PID directory open across the unlocked read.
        const auto generation = sample->generation;
        sample->next_sample = now + kSampleInterval;
        Fd process(fcntl(sample->process.get(), F_DUPFD_CLOEXEC, 3));
        lock.unlock();
        const long rss_kb = process.get() >= 0 ? read_rss(process.get()) : 0;
        lock.lock();
        if (generation == sample->generation) {
            sample->peak_kb = max(sample->peak_kb, rss_kb);
            if (sample->limit_kb > 0 && sample->peak_kb > sample->limit_kb && !sample->over_memory) {
                sample->over_memory = true;
                wake_dispatcher(sample->write_end.get());
            }
        }
    }
}
