#pragma once

#include <sys/resource.h>
#include <sys/types.h>

// The init process of a jail (see jail.hpp). It is PID 1, so it must live as long as the program.
// It starts nothing. It waits for the program and reports how the program ended.

// What the init process reports to the execution helper.
struct JailExit {
    int status;            // wait status of the program
    rusage usage;          // resource use of the program
    bool memory_denied;    // the kernel refused a large memory request (mmap or mremap, ENOMEM)
};

// Child of the init process, before exec. Lets init trace the program, so that init can see
// a refused memory request. Returns true if the program can go on to exec. Without support
// (other CPU architecture, ptrace or seccomp denied), it returns true and the program runs untraced.
bool trace_memory_requests();

// PID 1 of the jail. Waits for `program`, writes a JailExit to `result_fd` and exits.
// Closes every other descriptor first. Uses async-signal-safe calls only, because it runs
// after fork in a process that has threads.
[[noreturn]] void run_jail_init(pid_t program, int result_fd);
