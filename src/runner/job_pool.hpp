#pragma once

#include "runner/fd.hpp"

#include <semaphore.h>
#include <sys/resource.h>
#include <sys/types.h>

#include <array>
#include <condition_variable>
#include <cstddef>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

class JobPool {
public:
    static constexpr std::size_t kSlots = 2;

    class Lane {
    public:
        std::size_t index() const { return index_; }
        int fd() const { return wake_.get(); }
        void drain();
        bool stopping() const;
        bool cancelled() const;
        pid_t wait_child(pid_t pid, int* status, int options, rusage* usage);
        void publish(std::function<bool()> event);

    private:
        friend class JobPool;
        JobPool* pool_ = nullptr;
        std::size_t index_ = 0;
        Fd wake_;
        std::thread worker_;
        bool active_ = false;
        bool cancelled_ = false;
        std::string id_;

        pid_t reap_pid_ = 0;
        pid_t reap_result_ = 0;
        int reap_status_ = 0;
        int reap_error_ = 0;
        rusage reap_usage_{};
    };

    ~JobPool();
    bool start();
    int fd() const { return wake_.get(); }
    void drain();
    bool enqueue(std::string id, std::function<void(Lane&)> job);
    // Remove queued jobs of this id and cancel the active one. Returns true if one was active.
    bool cancel(const std::string& id);
    // Number of jobs waiting for a slot. The dispatcher stops reading input when this is high.
    std::size_t queued() const;
    void notify_children();
    void reap_requests();
    std::vector<std::function<bool()>> take_events();
    void stop();
    void fail();
    bool failed() const;
    bool idle() const;

private:
    struct Job {
        std::string id;
        std::function<void(Lane&)> run;
    };
    void work(Lane& lane);
    std::deque<Job>::iterator next_job();

    std::array<Lane, kSlots> lanes_;
    mutable std::mutex mutex_;
    std::condition_variable changed_;
    std::deque<Job> queued_;
    std::vector<std::function<bool()>> events_;
    Fd wake_;
    sem_t run_slots_{};
    bool semaphore_ready_ = false;
    bool stopping_ = false;
    bool failed_ = false;
};
