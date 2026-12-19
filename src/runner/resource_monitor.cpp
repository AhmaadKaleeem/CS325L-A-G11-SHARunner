#include "runner/resource_monitor.hpp"

#include <fcntl.h>
#include <poll.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <dirent.h>
#include <string.h>

#include <algorithm>
#include <cerrno>
#include <charconv>
#include <deque>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

using namespace std;

namespace {

constexpr size_t kMonitorStackBytes = 256 * 1024;
constexpr chrono::milliseconds kSampleInterval{50};
// A fork bomb must not make one sample slow. Processes beyond this count are not summed.
// A program with more processes is a fork bomb. RLIMIT_AS limits each of them, and the wall limit
// ends the run. A sample of 1024 processes takes a few ms of CPU.
constexpr size_t kMaxTreeProcesses = 1024;

// Value in KiB of a "Name:  123 kB" line of a /proc file of the process. Zero if absent.
long read_kb_field(int process_fd, const char* file, string_view label) {
    Fd status(openat(process_fd, file, O_RDONLY | O_CLOEXEC));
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
    const size_t field = contents.find(label);
    if (field == string_view::npos) return 0;
    const char* value = bytes + field + label.size();
    const char* end = bytes + length;
    while (value < end && (*value == ' ' || *value == '\t')) ++value;
    long value_kb = 0;
    if (from_chars(value, end, value_kb).ec != errc{}) return 0;
    return value_kb;
}

long read_rss(int process_fd) { return read_kb_field(process_fd, "status", "\nVmRSS:"); }

// Proportional size: a page that n processes share counts 1/n for each. Forked workers that share
// memory then do not count it once per process. Falls back to the resident size.
long read_pss(int process_fd) {
    const long pss = read_kb_field(process_fd, "smaps_rollup", "\nPss:");
    return pss > 0 ? pss : read_rss(process_fd);
}

// Process ids listed in <process>/task/<tid>/children, for every thread of the process.
// The files exist only if the kernel has CONFIG_PROC_CHILDREN. Without it the list is empty.
vector<pid_t> read_children(int process_fd) {
    vector<pid_t> children;
    const int task_fd = openat(process_fd, "task", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    DIR* tasks = task_fd >= 0 ? fdopendir(task_fd) : nullptr;
    if (!tasks) {
        if (task_fd >= 0) close(task_fd);
        return children;
    }
    while (const dirent* entry = readdir(tasks)) {
        if (entry->d_name[0] < '0' || entry->d_name[0] > '9') continue;
        Fd list(openat(task_fd, (string(entry->d_name) + "/children").c_str(), O_RDONLY | O_CLOEXEC));
        // Read to the end of the file. One read of 4096 bytes cuts the list of a process with many
        // children, and a cut number can name an unrelated process.
        string text;
        char bytes[4096];
        while (list.get() >= 0) {
            const ssize_t length = read(list.get(), bytes, sizeof bytes);
            if (length < 0 && errno == EINTR) continue;
            if (length <= 0) break;
            text.append(bytes, static_cast<size_t>(length));
        }
        const char* end = text.data() + text.size();
        for (const char* at = text.data(); at < end;) {
            while (at < end && *at == ' ') ++at;
            int pid = 0;
            const auto parsed = from_chars(at, end, pid);
            if (parsed.ec != errc{}) break;
            children.push_back(pid);
            at = parsed.ptr;
        }
    }
    closedir(tasks);
    return children;
}

// CPU time of the process in clock ticks, with the CPU time of children that it already reaped.
long read_cpu_ticks(int process_fd) {
    Fd stat(openat(process_fd, "stat", O_RDONLY | O_CLOEXEC));
    if (stat.get() < 0) return 0;
    char bytes[1024];
    const ssize_t length = read(stat.get(), bytes, sizeof bytes - 1);
    if (length <= 0) return 0;
    bytes[length] = '\0';
    // The name field can hold spaces and brackets. The fields after the last ')' are fixed.
    const char* at = strrchr(bytes, ')');
    if (!at) return 0;
    long total = 0;
    int field = 3;  // the field after the name is the third field of the line
    for (++at; *at && field <= 17; ++field) {
        while (*at == ' ') ++at;
        const char* end = at;
        while (*end && *end != ' ') ++end;
        long number = 0;
        if (field >= 14) from_chars(at, end, number);  // utime, stime, cutime, cstime
        total += number;
        at = end;
    }
    return total;
}

void wake_dispatcher(int fd);  // defined below

}  // namespace

// Resident memory and CPU time of the process and all its descendants. A program can start helpers
// that hold the memory or burn the CPU, so the leader alone is not enough.
TreeUse read_tree_use(int process_fd) {
    TreeUse total{0, read_cpu_ticks(process_fd)};
    // Each descendant is read through one open directory and then closed. A tree of 1000
    // processes must not use 1000 descriptors of the Runner.
    long members_kb = 0;
    deque<pid_t> pending;
    for (const pid_t child : read_children(process_fd)) pending.push_back(child);
    for (size_t visited = 1; !pending.empty() && visited < kMaxTreeProcesses; ++visited) {
        const pid_t pid = pending.front();
        pending.pop_front();
        Fd process(open(("/proc/" + to_string(pid)).c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC));
        if (process.get() < 0) continue;
        total.cpu_ticks += read_cpu_ticks(process.get());
        members_kb += read_pss(process.get());
        for (const pid_t child : read_children(process.get())) pending.push_back(child);
        ++total.descendants;
    }
    if (total.descendants == 0) {
        total.rss_kb = read_rss(process_fd);  // one process: its resident size is exact
        return total;
    }
    total.rss_kb = read_pss(process_fd) + members_kb;
    return total;
}

namespace {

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

void ResourceMonitor::watch(pid_t pid, Clock::time_point deadline, long limit_kb, size_t slot,
                            long cpu_limit_ms) {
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
    watch.cpu_limit_ms = cpu_limit_ms;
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
        const TreeUse use = process.get() >= 0 ? read_tree_use(process.get()) : TreeUse{};
        const long rss_kb = use.rss_kb;
        const long cpu_ms = use.cpu_ticks * 1000 / sysconf(_SC_CLK_TCK);
        lock.lock();
        if (generation == sample->generation) {
            if (sample->cpu_limit_ms > 0 && cpu_ms >= sample->cpu_limit_ms && !sample->expired) {
                sample->expired = true;
                wake_dispatcher(sample->write_end.get());
            }
            sample->peak_kb = max(sample->peak_kb, rss_kb);
            if (sample->limit_kb > 0 && sample->peak_kb > sample->limit_kb && !sample->over_memory) {
                sample->over_memory = true;
                wake_dispatcher(sample->write_end.get());
            }
        }
    }
}
