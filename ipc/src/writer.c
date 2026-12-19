#include <errno.h>
#include <string.h>
#include "sharunner/ipc.h"

void ipc_writer_init(ipc_writer *w, int fd, ipc_write_fn write_fn, ipc_clock_fn clock_fn) {
    w->fd = fd;
    w->broken = 0;
    w->head = w->count = 0;
    w->write_fn = write_fn;
    w->clock_fn = clock_fn;
}

ipc_err ipc_writer_push(ipc_writer *w, const char *frame, size_t len, int deadline_ms) {
    size_t tail;
    if (w->broken) return IPC_ERR_BROKEN;
    if (len > IPC_MAX_FRAME) return IPC_ERR_OVERLONG;
    if (len == 0 || frame[len - 1] != '\n') return IPC_ERR_VALUE;
    if (w->count == IPC_QUEUE_DEPTH) return IPC_ERR_FULL;
    tail = (w->head + w->count++) % IPC_QUEUE_DEPTH;
    memcpy(w->slot[tail].data, frame, len);
    w->slot[tail].len = len;
    w->slot[tail].deadline = w->clock_fn() + deadline_ms;
    return IPC_OK;
}

/* A dropped or partial frame would break ordering or framing, so failure is sticky. */
static ipc_err fail(ipc_writer *w, ipc_err why) {
    w->broken = 1;
    w->count = 0;
    return why;
}

ipc_err ipc_writer_flush(ipc_writer *w) {
    if (w->broken) return IPC_ERR_BROKEN;
    while (w->count) {
        long r = w->write_fn(w->fd, w->slot[w->head].data, w->slot[w->head].len);
        if (r < 0) {
            int e = errno;
            if (e != EINTR && e != EAGAIN && e != EWOULDBLOCK) return fail(w, IPC_ERR_BROKEN);
            if (ipc_writer_timeout_ms(w) == 0) return fail(w, IPC_ERR_TIMEOUT);
            if (e == EINTR) continue;
            return IPC_ERR_AGAIN;
        }
        if ((size_t)r != w->slot[w->head].len) return fail(w, IPC_ERR_BROKEN);
        w->head = (w->head + 1) % IPC_QUEUE_DEPTH;
        w->count--;
    }
    return IPC_OK;
}

int ipc_writer_pending(const ipc_writer *w) { return w->count != 0; }

int ipc_writer_timeout_ms(const ipc_writer *w) {
    int64_t left;
    if (!w->count) return -1;
    left = w->slot[w->head].deadline - w->clock_fn();
    return left > 0 ? (int)left : 0;
}

int ipc_writer_fd(const ipc_writer *w) { return w->fd; }
