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
    int ends[2];
    if (pipe2(ends, O_NONBLOCK | O_CLOEXEC) != 0) return false;
    read_end_.reset(ends[0]);
    write_end_.reset(ends[1]);

    pthread_attr_t attributes;
    if (pthread_attr_init(&attributes) != 0) return false;
    started_ = pthread_attr_setstacksize(&attributes, kMonitorStackBytes) == 0 &&
               pthread_create(&worker_, &attributes, run, this) == 0;
    pthread_attr_destroy(&attributes);
    return started_;
}

void ResourceMonitor::watch(pid_t pid, Clock::time_point deadline, long limit_kb) {
    const auto path = "/proc/" + to_string(pid);
    lock_guard lock(mutex_);
    ++generation_;
    process_.reset(open(path.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC));
    process_exit_.reset(syscall(SYS_pidfd_open, pid, 0));
    deadline_ = deadline;
    peak_kb_ = 0;
    limit_kb_ = limit_kb;
    over_memory_ = false;
    expired_ = false;
    watching_ = true;
    drain();
    changed_.notify_one();
}

void ResourceMonitor::unwatch() {
    lock_guard lock(mutex_);
    ++generation_;
    process_.reset();
    process_exit_.reset();
    watching_ = false;
    expired_ = false;
    drain();
    changed_.notify_one();
}

bool ResourceMonitor::drain() {
    char bytes[64];
    for (;;) {
        const ssize_t count = read(read_end_.get(), bytes, sizeof bytes);
        if (count > 0 || (count < 0 && errno == EINTR)) continue;
        return count < 0 && errno == EAGAIN;
    }
}

bool ResourceMonitor::expired() const {
    lock_guard lock(mutex_);
    return expired_;
}

bool ResourceMonitor::over_memory() const {
    lock_guard lock(mutex_);
    return over_memory_;
}

long ResourceMonitor::peak_kb() const {
    lock_guard lock(mutex_);
    return peak_kb_;
}

void* ResourceMonitor::run(void* self) {
    pthread_setname_np(pthread_self(), "sha-monitor");
    static_cast<ResourceMonitor*>(self)->monitor();
    return nullptr;
}

void ResourceMonitor::monitor() {
    unique_lock lock(mutex_);
    while (!stopping_) {
        changed_.wait(lock, [this] { return watching_ || stopping_; });
        const auto generation = generation_;
        auto next_sample = Clock::now() + kSampleInterval;

        while (!stopping_ && watching_ && generation == generation_) {
            const auto next_event = expired_ ? next_sample : min(deadline_, next_sample);
            changed_.wait_until(lock, next_event, [this, generation] {
                return stopping_ || generation != generation_;
            });
            if (stopping_ || generation != generation_) break;

            const auto now = Clock::now();
            if (!expired_ && now >= deadline_) {
                pollfd exit{process_exit_.get(), POLLIN, 0};
                const int ready = poll(&exit, 1, 0);
                if (ready == 1 && (exit.revents & (POLLIN | POLLHUP))) {
                    deadline_ = Clock::time_point::max();
                    continue;
                }
                // The dispatcher has its own deadline if the exit probe fails.
                if (exit.fd < 0 || ready < 0 || (exit.revents & (POLLERR | POLLNVAL))) {
                    deadline_ = Clock::time_point::max();
                    continue;
                }
                expired_ = true;
                const char byte = 1;
                ssize_t count;
                // A full pipe already has a pending wakeup.
                do count = write(write_end_.get(), &byte, 1);
                while (count < 0 && errno == EINTR);
            }

            if (now >= next_sample) {
                // Pin the watched PID directory across the unlocked read.
                Fd process(fcntl(process_.get(), F_DUPFD_CLOEXEC, 3));
                lock.unlock();
                const long rss_kb = process.get() >= 0 ? read_rss(process.get()) : 0;
                lock.lock();
                if (generation == generation_) {
                    peak_kb_ = max(peak_kb_, rss_kb);
                    if (limit_kb_ > 0 && peak_kb_ > limit_kb_ && !over_memory_) {
                        over_memory_ = true;
                        const char byte = 1;
                        ssize_t count;
                        do count = write(write_end_.get(), &byte, 1);
                        while (count < 0 && errno == EINTR);
                    }
                }
                next_sample = now + kSampleInterval;
            }
        }
    }
}
