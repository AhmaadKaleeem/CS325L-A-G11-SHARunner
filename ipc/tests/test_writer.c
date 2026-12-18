#include <errno.h>
#include <string.h>
#include "check.h"
#include "sharunner/ipc.h"

/* Scripted write(2): >0 errno to fail with, 0 accept all, -1 accept one byte. */
static int script[32], step;
static char sent[256];
static int64_t now;

static long fake_write(int fd, const void *buf, size_t n) {
    int s = script[step++];
    (void)fd;
    if (s > 0) { errno = s; return -1; }
    if (s < 0) n = 1;
    strncat(sent, buf, n);
    return (long)n;
}
static int64_t fake_clock(void) { return now; }

static void reset(ipc_writer *w) {
    memset(script, 0, sizeof script);
    sent[0] = '\0';
    step = 0;
    now = 0;
    ipc_writer_init(w, 7, fake_write, fake_clock);
}

int main(void) {
    static ipc_writer w;
    static char big[IPC_MAX_FRAME + 1];
    int i;

    /* EAGAIN keeps order and sends exactly one copy; EINTR retries */
    reset(&w);
    script[0] = EAGAIN;
    script[2] = EINTR;
    CHECK(ipc_writer_push(&w, "one\n", 4, 100) == IPC_OK);
    CHECK(ipc_writer_push(&w, "two\n", 4, 100) == IPC_OK);
    CHECK(ipc_writer_flush(&w) == IPC_ERR_AGAIN);
    CHECK(ipc_writer_pending(&w) && sent[0] == '\0' && ipc_writer_fd(&w) == 7);
    CHECK(ipc_writer_flush(&w) == IPC_OK);
    CHECK(strcmp(sent, "one\ntwo\n") == 0 && !ipc_writer_pending(&w));

    /* deadline expiry is final */
    reset(&w);
    script[0] = script[1] = EAGAIN;
    CHECK(ipc_writer_timeout_ms(&w) == -1);
    CHECK(ipc_writer_push(&w, "one\n", 4, 50) == IPC_OK);
    CHECK(ipc_writer_flush(&w) == IPC_ERR_AGAIN);
    now = 20;
    CHECK(ipc_writer_timeout_ms(&w) == 30);
    now = 50;
    CHECK(ipc_writer_flush(&w) == IPC_ERR_TIMEOUT);
    CHECK(ipc_writer_flush(&w) == IPC_ERR_BROKEN);

    /* a late flush still sends if the fd is writable: the deadline bounds stalls only */
    reset(&w);
    CHECK(ipc_writer_push(&w, "one\n", 4, 50) == IPC_OK);
    now = 1000;
    CHECK(ipc_writer_timeout_ms(&w) == 0);
    CHECK(ipc_writer_flush(&w) == IPC_OK && strcmp(sent, "one\n") == 0);

    /* short write and EPIPE break the channel, no suffix is sent */
    reset(&w);
    script[0] = -1;
    CHECK(ipc_writer_push(&w, "one\n", 4, 100) == IPC_OK);
    CHECK(ipc_writer_flush(&w) == IPC_ERR_BROKEN);
    CHECK(ipc_writer_flush(&w) == IPC_ERR_BROKEN);
    CHECK(ipc_writer_push(&w, "two\n", 4, 100) == IPC_ERR_BROKEN);
    CHECK(strcmp(sent, "o") == 0 && step == 1);
    reset(&w);
    script[0] = EPIPE;
    CHECK(ipc_writer_push(&w, "one\n", 4, 100) == IPC_OK);
    CHECK(ipc_writer_flush(&w) == IPC_ERR_BROKEN);

    /* bounded queue, wraps around, rejects non-frames */
    reset(&w);
    for (i = 0; i < IPC_QUEUE_DEPTH; i++) CHECK(ipc_writer_push(&w, "x\n", 2, 100) == IPC_OK);
    CHECK(ipc_writer_push(&w, "x\n", 2, 100) == IPC_ERR_FULL);
    CHECK(ipc_writer_flush(&w) == IPC_OK);
    CHECK(ipc_writer_push(&w, "y\n", 2, 100) == IPC_OK && ipc_writer_flush(&w) == IPC_OK);
    CHECK(strlen(sent) == 2 * (IPC_QUEUE_DEPTH + 1) && sent[strlen(sent) - 2] == 'y');
    CHECK(ipc_writer_push(&w, "no-lf", 5, 100) == IPC_ERR_VALUE);
    memset(big, 'x', sizeof big);
    big[IPC_MAX_FRAME] = '\n';
    CHECK(ipc_writer_push(&w, big, sizeof big, 100) == IPC_ERR_OVERLONG);
    DONE();
}
