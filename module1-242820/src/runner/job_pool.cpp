#include "runner/job_pool.hpp"

#include <poll.h>
#include <sys/eventfd.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <system_error>
#include <utility>

using namespace std;

namespace {

void notify(int fd) {
    if (fd < 0) return;
    int result;
    do result = eventfd_write(fd, 1);
    while (result < 0 && errno == EINTR);
}

void drain_wakeup(int fd) {
    eventfd_t count;
    int result;
    do result = eventfd_read(fd, &count);
    while (result < 0 && errno == EINTR);
}

}  // namespace

bool JobPool::start() {
    if (semaphore_ready_) return false;
    if (sem_init(&run_slots_, 0, kSlots) != 0) return false;
    semaphore_ready_ = true;
    wake_.reset(eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK));
    if (fd() < 0) return false;
    for (size_t index = 0; index < lanes_.size(); ++index) {
        auto& lane = lanes_[index];
        lane.pool_ = this;
        lane.index_ = index;
        lane.wake_.reset(eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK));
        if (lane.fd() < 0) return false;
    }
    try {
        for (auto& lane : lanes_) {
            Lane* worker = &lane;
            lane.worker_ = thread([this, worker] {
                // Create this thread's heap now. A low address-space limit set later cannot then
                // leave the thread without memory, which would stop the whole Runner.
                void* volatile heap = malloc(1);
                free(heap);
                work(*worker);
            });
        }
    } catch (const system_error&) {
        stop();
        return false;
    }
    return true;
}

JobPool::~JobPool() {
    stop();
    // Keep answering wait requests even if the dispatcher exits on an I/O error.
    while (!idle()) {
        pollfd channel{fd(), POLLIN, 0};
        poll(&channel, 1, 50);
        drain();
        reap_requests();
    }
    for (auto& lane : lanes_) {
        if (lane.worker_.joinable()) lane.worker_.join();
    }
    if (semaphore_ready_) sem_destroy(&run_slots_);
}

void JobPool::drain() { drain_wakeup(fd()); }

void JobPool::Lane::drain() { drain_wakeup(fd()); }

bool JobPool::Lane::stopping() const {
    lock_guard lock(pool_->mutex_);
    return pool_->stopping_;
}

bool JobPool::Lane::cancelled() const {
    lock_guard lock(pool_->mutex_);
    return cancelled_;
}

bool JobPool::enqueue(string id, function<void(Lane&)> job) {
    {
        lock_guard lock(mutex_);
        if (stopping_) return false;
        queued_.push_back({move(id), move(job)});
    }
    changed_.notify_all();
    return true;
}

bool JobPool::cancel(const string& id) {
    bool active = false;
    {
        lock_guard lock(mutex_);
        queued_.erase(remove_if(queued_.begin(), queued_.end(), [&](const Job& job) {
            return job.id == id;
        }), queued_.end());
        for (auto& lane : lanes_) {
            if (!lane.active_ || lane.id_ != id) continue;
            lane.cancelled_ = true;
            notify(lane.fd());
            active = true;
        }
    }
    changed_.notify_all();
    return active;
}

size_t JobPool::queued() const {
    lock_guard lock(mutex_);
    return queued_.size();
}

void JobPool::notify_children() {
    for (const auto& lane : lanes_) notify(lane.fd());
}

deque<JobPool::Job>::iterator JobPool::next_job() {
    return find_if(queued_.begin(), queued_.end(), [&](const Job& job) {
        return none_of(lanes_.begin(), lanes_.end(), [&](const Lane& lane) {
            return lane.active_ && lane.id_ == job.id;
        });
    });
}

void JobPool::work(Lane& lane) {
    unique_lock lock(mutex_);
    while (true) {
        changed_.wait(lock, [&] { return stopping_ || next_job() != queued_.end(); });
        if (stopping_) return;
        int acquired;
        do acquired = sem_trywait(&run_slots_);
        while (acquired < 0 && errno == EINTR);
        if (acquired != 0) {
            lock.unlock();
            fail();
            return;
        }
        const auto next = next_job();
        Job job = move(*next);
        queued_.erase(next);
        lane.active_ = true;
        lane.id_ = move(job.id);
        lane.cancelled_ = false;
        lock.unlock();
        lane.drain();
        try {
            job.run(lane);
        } catch (...) {
            fail();
        }
        lock.lock();
        lane.active_ = false;
        lane.id_.clear();
        if (sem_post(&run_slots_) != 0) events_.push_back([] { return false; });
        notify(fd());
        changed_.notify_all();
    }
}

pid_t JobPool::Lane::wait_child(pid_t pid, int* status, int options, rusage* usage) {
    siginfo_t info{};
    int observed;
    do observed = waitid(P_PID, static_cast<id_t>(pid), &info,
                         WEXITED | WNOWAIT | __WNOTHREAD | (options & WNOHANG));
    while (observed < 0 && errno == EINTR);
    if (observed < 0) return -1;
    if (info.si_pid == 0) return 0;

    unique_lock lock(pool_->mutex_);
    reap_pid_ = pid;
    notify(pool_->fd());
    pool_->changed_.wait(lock, [&] { return reap_pid_ == 0; });
    if (reap_result_ == pid) {
        if (status) *status = reap_status_;
        if (usage) *usage = reap_usage_;
    }
    if (reap_result_ < 0) errno = reap_error_;
    return reap_result_;
}

void JobPool::reap_requests() {
    bool reaped = false;
    {
        lock_guard lock(mutex_);
        for (auto& lane : lanes_) {
            if (lane.reap_pid_ == 0) continue;
            do lane.reap_result_ = wait4(lane.reap_pid_, &lane.reap_status_, WNOHANG, &lane.reap_usage_);
            while (lane.reap_result_ < 0 && errno == EINTR);
            lane.reap_error_ = lane.reap_result_ < 0 ? errno : 0;
            lane.reap_pid_ = 0;
            reaped = true;
        }
    }
    if (reaped) changed_.notify_all();
}

void JobPool::Lane::publish(function<bool()> event) {
    {
        lock_guard lock(pool_->mutex_);
        pool_->events_.push_back(move(event));
    }
    notify(pool_->fd());
}

vector<function<bool()>> JobPool::take_events() {
    vector<function<bool()>> events;
    lock_guard lock(mutex_);
    events.swap(events_);
    return events;
}

void JobPool::stop() {
    {
        lock_guard lock(mutex_);
        stopping_ = true;
        queued_.clear();
    }
    notify_children();
    notify(fd());
    changed_.notify_all();
}

void JobPool::fail() {
    {
        lock_guard lock(mutex_);
        failed_ = true;
        stopping_ = true;
        queued_.clear();
    }
    notify_children();
    notify(fd());
    changed_.notify_all();
}

bool JobPool::failed() const {
    lock_guard lock(mutex_);
    return failed_;
}

bool JobPool::idle() const {
    lock_guard lock(mutex_);
    return queued_.empty() && none_of(lanes_.begin(), lanes_.end(),
        [](const Lane& lane) { return lane.active_; });
}
