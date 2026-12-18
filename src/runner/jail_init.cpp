#include "runner/jail_init.hpp"

#include <errno.h>
#include <linux/audit.h>
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <elf.h>
#include <signal.h>
#include <sys/prctl.h>
#include <sys/ptrace.h>
#include <sys/syscall.h>
#include <sys/uio.h>
#include <sys/user.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cstddef>

#if defined(__x86_64__)
#define SHA_AUDIT_ARCH AUDIT_ARCH_X86_64
#elif defined(__aarch64__)
#define SHA_AUDIT_ARCH AUDIT_ARCH_AARCH64
#endif

namespace {

#ifdef SHA_AUDIT_ARCH

// Only requests of at least this size are traced. Small requests are far more frequent.
constexpr unsigned kLargeRequest = 1u << 20;
constexpr unsigned kSeccompArg1Low = offsetof(seccomp_data, args[1]);
constexpr unsigned kSeccompArg1High = kSeccompArg1Low + 4;
constexpr unsigned kSeccompArg2Low = offsetof(seccomp_data, args[2]);
constexpr unsigned kSeccompArg2High = kSeccompArg2Low + 4;

bool install_filter() {
    // Trace mmap (length is argument 1) and mremap (new length is argument 2) for large lengths.
    sock_filter code[] = {
        /* 0 */ BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(seccomp_data, arch)),
        /* 1 */ BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SHA_AUDIT_ARCH, 0, 11),
        /* 2 */ BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(seccomp_data, nr)),
        /* 3 */ BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, __NR_mmap, 1, 0),
        /* 4 */ BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, __NR_mremap, 4, 8),
        /* 5 */ BPF_STMT(BPF_LD | BPF_W | BPF_ABS, kSeccompArg1High),
        /* 6 */ BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, 0, 0, 7),
        /* 7 */ BPF_STMT(BPF_LD | BPF_W | BPF_ABS, kSeccompArg1Low),
        /* 8 */ BPF_JUMP(BPF_JMP | BPF_JGE | BPF_K, kLargeRequest, 5, 4),
        /* 9 */ BPF_STMT(BPF_LD | BPF_W | BPF_ABS, kSeccompArg2High),
        /* 10 */ BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, 0, 0, 3),
        /* 11 */ BPF_STMT(BPF_LD | BPF_W | BPF_ABS, kSeccompArg2Low),
        /* 12 */ BPF_JUMP(BPF_JMP | BPF_JGE | BPF_K, kLargeRequest, 1, 0),
        /* 13 */ BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW),
        /* 14 */ BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_TRACE),
    };
    sock_fprog program{static_cast<unsigned short>(sizeof code / sizeof code[0]), code};
    return prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) == 0 &&
           syscall(SYS_seccomp, SECCOMP_SET_MODE_FILTER, 0, &program) == 0;
}

// Return value of the system call that the tracee just finished.
bool syscall_result(pid_t tracee, long& value) {
    user_regs_struct registers;
    iovec buffer{&registers, sizeof registers};
    if (ptrace(PTRACE_GETREGSET, tracee, NT_PRSTATUS, &buffer) != 0) return false;
#if defined(__x86_64__)
    value = static_cast<long>(registers.rax);
#else
    value = static_cast<long>(registers.regs[0]);
#endif
    return true;
}

constexpr long kTraceOptions = PTRACE_O_TRACESYSGOOD | PTRACE_O_TRACESECCOMP | PTRACE_O_TRACEEXEC |
                               PTRACE_O_TRACEFORK | PTRACE_O_TRACEVFORK | PTRACE_O_TRACECLONE |
                               PTRACE_O_EXITKILL;

#endif  // SHA_AUDIT_ARCH

}  // namespace

bool trace_memory_requests() {
#ifdef SHA_AUDIT_ARCH
    // Become a tracee of init and wait for it to set the options. If tracing is not allowed,
    // run without it. Init then sees no stop and only waits for the exit.
    if (ptrace(PTRACE_TRACEME, 0, 0, 0) != 0) return true;
    if (raise(SIGSTOP) != 0) return false;
    install_filter();  // If this fails, the program runs without the memory check.
#endif
    return true;
}

[[noreturn]] void run_jail_init(pid_t program, int result_fd) {
    // Hold no pipe of the program. A stdin write end kept here would stop the program from seeing EOF.
    if (result_fd > 3) (void)!close_range(3, result_fd - 1, 0);
    (void)!close_range(result_fd + 1, ~0U, 0);

    JailExit report{};
    bool options_set = false;
    pid_t awaiting = 0;  // a tracee that must stop at the end of a traced system call
    for (;;) {
        int status = 0;
        rusage usage{};
        const pid_t pid = wait4(awaiting ? awaiting : -1, &status, __WALL, &usage);
        if (pid < 0) {
            if (errno == EINTR) continue;
            if (awaiting) { awaiting = 0; continue; }  // the tracee ended. Wait for others.
            break;
        }
        if (!WIFSTOPPED(status)) {
            if (pid == awaiting) awaiting = 0;
            if (pid == program) {
                report.status = status;
                report.usage = usage;
                break;
            }
            continue;  // an orphan of the jail
        }

#ifdef SHA_AUDIT_ARCH
        const int signal = WSTOPSIG(status);
        const int event = status >> 16;
        int inject = 0;
        if (pid == program && !options_set && signal == SIGSTOP) {
            options_set = true;
            (void)!ptrace(PTRACE_SETOPTIONS, pid, 0, kTraceOptions);
        } else if (event == PTRACE_EVENT_SECCOMP) {
            awaiting = pid;
            (void)!ptrace(PTRACE_SYSCALL, pid, 0, 0);
            continue;
        } else if (signal == (SIGTRAP | 0x80)) {
            long value = 0;
            if (syscall_result(pid, value) && value == -ENOMEM) report.memory_denied = true;
            awaiting = 0;
        } else if (event != 0) {
            // exec, fork, vfork or clone: nothing to do. A new tracee starts with a stop.
        } else if (signal == SIGSTOP) {
            // A new tracee starts with a SIGSTOP that the kernel sends. A user SIGSTOP is passed on.
            siginfo_t info{};
            if (ptrace(PTRACE_GETSIGINFO, pid, 0, &info) != 0 || info.si_code != SI_KERNEL) inject = signal;
        } else {
            inject = signal;  // pass the signal to the program
        }
        (void)!ptrace(PTRACE_CONT, pid, 0, inject);
#endif
    }
    (void)!write(result_fd, &report, sizeof report);
    _exit(0);
}
