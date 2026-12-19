#include "runner/jail.hpp"

#include <fcntl.h>
#include <sched.h>
#include <sys/mount.h>
#include <sys/stat.h>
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

// Size of the tmpfs that replaces the session directory. It holds two empty directories only.
constexpr const char* kSessionTmpfsOptions = "size=64k,nr_inodes=16,mode=0700";

namespace {

constexpr size_t kDescriptorPathBytes = 32;  // "/proc/self/fd/" and the digits of an int

// Writes "/proc/self/fd/<fd>" into buffer. No allocation, so a forked child can call it.
void descriptor_path(int fd, char (&buffer)[kDescriptorPathBytes]) {
    const char prefix[] = "/proc/self/fd/";
    size_t length = 0;
    for (const char c : prefix) {
        if (c != '\0') buffer[length++] = c;
    }
    char digits[12];
    size_t count = 0;
    do digits[count++] = static_cast<char>('0' + fd % 10);
    while ((fd /= 10) > 0);
    while (count > 0) buffer[length++] = digits[--count];
    buffer[length] = '\0';
}

}  // namespace

bool setup_jail_mounts(const JailPaths* paths) {
    // The mounts below must not reach the namespace of the Runner.
    if (unshare(CLONE_NEWNS) != 0) return false;
    if (mount(nullptr, "/", nullptr, MS_REC | MS_PRIVATE, nullptr) != 0) return false;
    if (paths) {
        // Open the own workspace in the new mount namespace. A descriptor from the old namespace
        // cannot be a bind source. The tmpfs then hides the rest, and the bind brings the workspace back.
        const int own = open(paths->own.c_str(), O_PATH | O_DIRECTORY | O_CLOEXEC);
        if (own < 0) return false;
        char source[kDescriptorPathBytes];
        descriptor_path(own, source);
        const bool bound =
            mount("sha-session", paths->root.c_str(), "tmpfs", MS_NOSUID | MS_NODEV, kSessionTmpfsOptions) == 0 &&
            mkdir(paths->run.c_str(), 0700) == 0 && mkdir(paths->own.c_str(), 0700) == 0 &&
            mount(source, paths->own.c_str(), nullptr, MS_BIND, nullptr) == 0;
        close(own);
        if (!bound) return false;
    }
    return mount("proc", "/proc", "proc", MS_NOSUID | MS_NODEV | MS_NOEXEC, nullptr) == 0;
}

namespace {

int exit_code_of(pid_t pid) {
    int status = 0;
    while (waitpid(pid, &status, 0) < 0) {
        if (errno != EINTR) return -1;
    }
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

}  // namespace

bool jail_available() {
    const pid_t pid = fork();
    if (pid < 0) return false;
    if (pid == 0) {
        if (!enter_jail()) _exit(1);
        // The first child of the new PID namespace tries the mounts that a job needs.
        const pid_t init = fork();
        if (init < 0) _exit(1);
        if (init == 0) _exit(setup_jail_mounts(nullptr) ? 0 : 1);
        _exit(exit_code_of(init) == 0 ? 0 : 1);
    }
    return exit_code_of(pid) == 0;
}
