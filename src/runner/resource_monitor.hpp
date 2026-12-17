#pragma once

#include "runner/fd.hpp"

#include <pthread.h>
#include <sys/types.h>

#include <chrono>
#include <condition_variable>
#include <mutex>

class ResourceMonitor {
public:
    using Clock = std::chrono::steady_clock;

    ~ResourceMonitor();
    bool start();
    int fd() const { return read_end_.get(); }
    void watch(pid_t pid, Clock::time_point deadline);
    void unwatch();
    bool drain();
    bool expired() const;
    long peak_kb() const;

private:
    static void* run(void* self);
    void monitor();

    Fd read_end_;
    Fd write_end_;
    pthread_t worker_{};
    bool started_ = false;

    mutable std::mutex mutex_;
    std::condition_variable changed_;
    bool stopping_ = false;
    bool watching_ = false;
    bool expired_ = false;
    unsigned long generation_ = 0;
    Fd process_;
    Fd process_exit_;
    Clock::time_point deadline_{};
    long peak_kb_ = 0;
};
