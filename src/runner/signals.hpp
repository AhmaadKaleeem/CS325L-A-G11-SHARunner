#pragma once

#include "runner/fd.hpp"

#include <signal.h>
#include <sys/resource.h>
#include <sys/types.h>

#include <vector>

struct ChildExit {
    pid_t pid;
    int status;
    rusage usage;
};

// One instance per Runner process. The dispatcher owns all calls to reap().
class RunnerSignals {
public:
    ~RunnerSignals();

    bool start();
    bool stopping() const;
    int fd() const { return read_end_.get(); }
    bool drain() const;
    bool reap(std::vector<ChildExit>& exits, bool wait_for_exit = false) const;

private:
    Fd read_end_;
    Fd write_end_;
    struct sigaction old_child_{};
    struct sigaction old_interrupt_{};
    sigset_t old_mask_{};
    bool child_installed_ = false;
    bool interrupt_installed_ = false;
    bool mask_saved_ = false;
};
