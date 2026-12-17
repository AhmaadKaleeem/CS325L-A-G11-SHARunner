/* The only POSIX-dependent part. Creating and removing FIFOs belongs to the GUI. */
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include "sharunner/ipc.h"

_Static_assert(PIPE_BUF > IPC_MAX_FRAME, "frames must be atomic");

ipc_err ipc_fifo_open(const char *path, int *fd) {
    struct stat st;
    /* O_RDWR: opening never blocks on start order, and reads never see EOF (ADR-001). */
    int f = open(path, O_RDWR | O_NONBLOCK | O_CLOEXEC | O_NOFOLLOW);
    if (f < 0) return IPC_ERR_IO;
    if (fstat(f, &st) != 0 || !S_ISFIFO(st.st_mode) || st.st_uid != geteuid()) {
        close(f);
        return IPC_ERR_IO;
    }
    *fd = f;
    return IPC_OK;
}

/* One read per call, so one busy channel cannot starve a poll() loop. */
ipc_err ipc_read(int fd, ipc_framer *f, ipc_line_fn cb, void *ctx) {
    char chunk[4096];
    ssize_t n = read(fd, chunk, sizeof chunk);
    if (n > 0) {
        ipc_framer_feed(f, chunk, (size_t)n, cb, ctx);
        return IPC_OK;
    }
    if (n == 0) return IPC_ERR_EOF;
    if (errno == EINTR) return IPC_ERR_INTR;
    return errno == EAGAIN || errno == EWOULDBLOCK ? IPC_ERR_AGAIN : IPC_ERR_IO;
}

/* A blocking fd would freeze the caller past every deadline, so switch it here. */
long ipc_write(int fd, const void *buf, size_t n) {
    int flags = fcntl(fd, F_GETFL);
    if (flags < 0 || (!(flags & O_NONBLOCK) && fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0)) return -1;
    return (long)write(fd, buf, n);
}

int64_t ipc_now_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}
