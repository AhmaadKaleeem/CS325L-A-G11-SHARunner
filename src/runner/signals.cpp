#include "runner/signals.hpp"

#include <fcntl.h>
#include <pthread.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>

using namespace std;

namespace {

volatile sig_atomic_t wake_fd = -1;
volatile sig_atomic_t stop_requested = 0;

void notify_dispatcher(int signal) {
    const int saved_errno = errno;
    if (signal == SIGINT) stop_requested = 1;
    const char byte = 1;
    // A full pipe already has a wakeup pending.
    (void)!write(wake_fd, &byte, 1);
    errno = saved_errno;
}

}  // namespace

bool RunnerSignals::start() {
    if (wake_fd >= 0) return false;
    int ends[2];
    if (pipe2(ends, O_NONBLOCK | O_CLOEXEC) != 0) return false;
    read_end_.reset(ends[0]);
    write_end_.reset(ends[1]);
    wake_fd = write_end_.get();
    stop_requested = 0;

    struct sigaction action{};
    action.sa_handler = notify_dispatcher;
    // Keep the two handlers from interrupting each other's pipe writes.
    sigemptyset(&action.sa_mask);
    sigaddset(&action.sa_mask, SIGCHLD);
    sigaddset(&action.sa_mask, SIGINT);
    action.sa_flags = SA_NOCLDSTOP;
    child_installed_ = sigaction(SIGCHLD, &action, &old_child_) == 0;
    if (!child_installed_) return false;
    action.sa_flags = 0;
    interrupt_installed_ = sigaction(SIGINT, &action, &old_interrupt_) == 0;
    if (!interrupt_installed_) return false;
    // A launcher can pass a blocked signal mask through exec.
    mask_saved_ = pthread_sigmask(SIG_UNBLOCK, &action.sa_mask, &old_mask_) == 0;
    return mask_saved_;
}

RunnerSignals::~RunnerSignals() {
    if (mask_saved_) pthread_sigmask(SIG_SETMASK, &old_mask_, nullptr);
    if (interrupt_installed_) sigaction(SIGINT, &old_interrupt_, nullptr);
    if (child_installed_) sigaction(SIGCHLD, &old_child_, nullptr);
    if (write_end_.get() >= 0) wake_fd = -1;
}

bool RunnerSignals::stopping() const {
    return stop_requested != 0;
}

bool RunnerSignals::drain() const {
    char bytes[256];
    for (;;) {
        const ssize_t count = read(fd(), bytes, sizeof bytes);
        if (count > 0 || (count < 0 && errno == EINTR)) continue;
        return count < 0 && errno == EAGAIN;
    }
}

bool RunnerSignals::reap(vector<ChildExit>& exits, bool wait_for_exit) const {
    if (!drain()) return false;
    int options = wait_for_exit ? 0 : WNOHANG;
    for (;;) {
        ChildExit exit{};
        exit.pid = wait4(-1, &exit.status, options, &exit.usage);
        if (exit.pid > 0) {
            if (WIFEXITED(exit.status) || WIFSIGNALED(exit.status)) {
                exits.push_back(exit);
                options = WNOHANG;
            }
        } else if (exit.pid == 0 || errno == ECHILD) {
            return true;
        } else if (errno != EINTR) {
            return false;
        }
    }
}
