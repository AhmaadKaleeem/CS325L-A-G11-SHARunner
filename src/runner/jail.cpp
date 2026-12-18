#include "runner/jail.hpp"

#include <fcntl.h>
#include <sched.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#include <cstdio>
#include <string>

using namespace std;

namespace {

bool write_file(const char* path, const string& text) {
    const int fd = open(path, O_WRONLY | O_CLOEXEC);
    if (fd < 0) return false;
    const ssize_t count = write(fd, text.data(), text.size());
    const int closed = close(fd);
    return count == static_cast<ssize_t>(text.size()) && closed == 0;
}

}  // namespace

bool enter_jail() {
    const uid_t user = geteuid();
    const gid_t group = getegid();
    if (unshare(CLONE_NEWUSER | CLONE_NEWPID) != 0) return false;
    // Map our own ids to themselves, so that file access does not change.
    // The kernel requires "deny" before it accepts a group map from an unprivileged process.
    return write_file("/proc/self/setgroups", "deny") &&
           write_file("/proc/self/uid_map", to_string(user) + " " + to_string(user) + " 1\n") &&
           write_file("/proc/self/gid_map", to_string(group) + " " + to_string(group) + " 1\n");
}

bool jail_available() {
    const pid_t pid = fork();
    if (pid < 0) return false;
    if (pid == 0) _exit(enter_jail() ? 0 : 1);
    int status = 0;
    while (waitpid(pid, &status, 0) < 0) {
        if (errno != EINTR) return false;
    }
    return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}
