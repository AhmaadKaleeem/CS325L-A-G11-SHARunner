#include <fcntl.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include "check.h"
#include "sharunner/ipc.h"

static char dir[] = "/tmp/ipc-test-XXXXXX";
static char fifo[64], other[64];
static char got[IPC_MAX_FRAME];
static int lines;

static void keep(void *ctx, ipc_err err, const char *line, size_t len) {
    (void)ctx;
    if (err != IPC_OK) return;
    memcpy(got, line, len);
    got[len] = '\0';
    lines++;
}

static void test_open(void) {
    int fd = -1, f;
    snprintf(other, sizeof other, "%s/regular", dir);
    f = open(other, O_CREAT | O_WRONLY, 0600);
    close(f);
    CHECK(ipc_fifo_open(other, &fd) == IPC_ERR_IO);
    unlink(other);
    CHECK(ipc_fifo_open(other, &fd) == IPC_ERR_IO); /* missing */
    CHECK(symlink(fifo, other) == 0);
    CHECK(ipc_fifo_open(other, &fd) == IPC_ERR_IO); /* symlink */
    unlink(other);
    if (geteuid() == 0) { /* needs root to hand a FIFO to another user */
        CHECK(mkfifo(other, 0666) == 0 && chown(other, 1, 1) == 0);
        CHECK(ipc_fifo_open(other, &fd) == IPC_ERR_IO);
        unlink(other);
    }
    CHECK(ipc_fifo_open(fifo, &fd) == IPC_OK);
    CHECK(fcntl(fd, F_GETFD) & FD_CLOEXEC);
    CHECK(fcntl(fd, F_GETFL) & O_NONBLOCK);
    close(fd);
}

static void test_transfer(void) {
    static ipc_writer w;
    static ipc_framer f;
    int fd, i, pushed = 0;
    char frame[1024];
    pid_t child;

    CHECK(ipc_fifo_open(fifo, &fd) == IPC_OK);
    ipc_framer_init(&f);
    CHECK(ipc_read(fd, &f, keep, 0) == IPC_ERR_AGAIN);

    /* another process writes a frame */
    child = fork();
    if (child == 0) {
        static ipc_writer cw;
        ipc_writer_init(&cw, fd, ipc_write, ipc_now_ms);
        _exit(ipc_writer_push(&cw, "hello\n", 6, 1000) == IPC_OK && ipc_writer_flush(&cw) == IPC_OK ? 0 : 1);
    }
    CHECK(waitpid(child, &i, 0) == child && i == 0);
    CHECK(ipc_read(fd, &f, keep, 0) == IPC_OK && lines == 1 && strcmp(got, "hello") == 0);

    /* fill the pipe: the writer backs off, then every frame arrives whole and once */
    memset(frame, 'z', sizeof frame);
    frame[sizeof frame - 1] = '\n';
    ipc_writer_init(&w, fd, ipc_write, ipc_now_ms);
    for (i = 0; i < 4096; i++) {
        CHECK(ipc_writer_push(&w, frame, sizeof frame, 5000) == IPC_OK);
        pushed++;
        if (ipc_writer_flush(&w) == IPC_ERR_AGAIN) break;
    }
    CHECK(ipc_writer_pending(&w));
    lines = 0;
    while (ipc_read(fd, &f, keep, 0) == IPC_OK) {}
    CHECK(ipc_writer_flush(&w) == IPC_OK);
    while (ipc_read(fd, &f, keep, 0) == IPC_OK) {}
    CHECK(lines == pushed && strlen(got) == sizeof frame - 1);
    close(fd);
}

int main(void) {
    int fds[2];
    ipc_framer f;
    int64_t t0 = ipc_now_ms();

    CHECK(mkdtemp(dir) != 0);
    snprintf(fifo, sizeof fifo, "%s/link.fifo", dir);
    CHECK(mkfifo(fifo, 0600) == 0);
    test_open();
    test_transfer();
    unlink(fifo);
    rmdir(dir);

    /* plain pipes (QProcess stdio): EOF and a vanished reader are reported */
    signal(SIGPIPE, SIG_IGN);
    ipc_framer_init(&f);
    CHECK(pipe(fds) == 0);
    close(fds[1]);
    CHECK(ipc_read(fds[0], &f, keep, 0) == IPC_ERR_EOF);
    close(fds[0]);
    {
        static ipc_writer w;
        CHECK(pipe(fds) == 0);
        close(fds[0]);
        ipc_writer_init(&w, fds[1], ipc_write, ipc_now_ms);
        CHECK(ipc_writer_push(&w, "x\n", 2, 1000) == IPC_OK);
        CHECK(ipc_writer_flush(&w) == IPC_ERR_BROKEN);
        close(fds[1]);
    }
    CHECK(ipc_now_ms() >= t0);
    DONE();
}
