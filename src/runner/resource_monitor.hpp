#pragma once

#include "runner/fd.hpp"

#include <pthread.h>
#include <sys/types.h>

#include <array>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <mutex>

// Memory and CPU time of a process and its descendants, read from /proc.
struct TreeUse {
    long rss_kb = 0;      // resident memory, KiB. Shared pages count once (proportional size).
    long cpu_ticks = 0;   // user + system CPU time, in clock ticks
    long descendants = 0; // descendants that were read, without the process itself
};

// process_fd: an open /proc/<pid> directory. At most 1024 processes are read.
TreeUse read_tree_use(int process_fd);

class ResourceMonitor {
public:
    using Clock = std::chrono::steady_clock;
    static constexpr std::size_t kSlots = 2;

    ~ResourceMonitor();
    bool start();
    int fd(std::size_t slot = 0) const { return watches_[slot].read_end.get(); }
    // limit_kb > 0: signal when the sampled resident memory exceeds it.
    // cpu_limit_ms > 0: signal (as an expired deadline) when the sampled CPU time of the program
    // and its descendants reaches it. The deadline is the elapsed-time limit.
    void watch(pid_t pid, Clock::time_point deadline, long limit_kb = 0,
               std::size_t slot = 0, long cpu_limit_ms = 0);
    void unwatch(std::size_t slot = 0);
    bool drain(std::size_t slot = 0);
    bool expired(std::size_t slot = 0) const;
    bool over_memory(std::size_t slot = 0) const;
    long peak_kb(std::size_t slot = 0) const;

private:
    static void* run(void* self);
    void monitor();

    struct Watch {
        Fd read_end;
        Fd write_end;
        Fd process;
        Fd process_exit;
        Clock::time_point deadline{};
        Clock::time_point next_sample{};
        unsigned long generation = 0;
        long peak_kb = 0;
        long limit_kb = 0;
        long cpu_limit_ms = 0;
        bool watching = false;
        bool expired = false;
        bool over_memory = false;
    };

    std::array<Watch, kSlots> watches_;
    pthread_t worker_{};
    bool started_ = false;

    mutable std::mutex mutex_;
    std::condition_variable changed_;
    bool stopping_ = false;
};
