/* Drives the library with contract stimuli and prints what it did, one "channel value" per line.
 * Usage: contract_observe (<fifo channel> <chunk file> | writer -)... */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "sharunner/ipc.h"

static const char *const NAMES[] = {"contest_to_runner", "runner_to_checker",
                                    "checker_to_runner", "checker_to_contest"};
static ipc_framer framers[4];

static void observe(void *ctx, ipc_err err, const char *line, size_t len) {
    static ipc_msg m;
    if (err == IPC_OK) err = ipc_parse(*(ipc_channel *)ctx, line, len, &m);
    if (err == IPC_ERR_OVERLONG) puts("reject overlong");
    else if (err != IPC_OK) printf("reject %d\n", (int)err);
    else if (m.op == IPC_SUB) puts("parsed SUB");
    else if (m.op == IPC_RUN) printf("parsed RUN:%u\n", (unsigned)m.test);
    else printf("parsed %d\n", (int)m.op);
}

/* EAGAIN once, then accept everything. */
static int calls, copies;
static char frame[IPC_MAX_FRAME], sent[IPC_MAX_FRAME];
static size_t sent_len;
static long busy_once(int fd, const void *buf, size_t n) {
    (void)fd;
    if (calls++ == 0) { errno = EAGAIN; return -1; }
    memcpy(sent, buf, n);
    sent_len = n;
    copies++;
    return (long)n;
}
static int64_t still(void) { return 0; }

static int write_scenario(void) {
    static ipc_writer w;
    static ipc_msg m;
    size_t len;
    m.op = IPC_RELEASE;
    memset(m.id, 'a', IPC_TOKEN_LEN);
    if (ipc_format(IPC_CHECKER_TO_GUI, &m, frame, sizeof frame, &len) != IPC_OK) return 1;
    ipc_writer_init(&w, -1, busy_once, still);
    if (ipc_writer_push(&w, frame, len, 1) != IPC_OK) return 1;
    if (ipc_writer_flush(&w) != IPC_ERR_AGAIN || ipc_writer_flush(&w) != IPC_OK) return 1;
    if (copies == 1 && sent_len == len && memcmp(sent, frame, len) == 0) puts("write one complete frame");
    return 0;
}

int main(int argc, char **argv) {
    int i, c;
    char chunk[8192];
    for (c = 0; c < 4; c++) ipc_framer_init(&framers[c]);
    for (i = 1; i + 1 < argc; i += 2) {
        ipc_channel ch;
        FILE *in;
        size_t n;
        if (strcmp(argv[i], "writer") == 0) {
            if (write_scenario() != 0) return 1;
            continue;
        }
        for (c = 0; c < 4 && strcmp(argv[i], NAMES[c]) != 0; c++) {}
        if (c == 4 || !(in = fopen(argv[i + 1], "rb"))) return 2;
        ch = (ipc_channel)c; /* the first four ipc_channel values are the FIFOs, in NAMES order */
        while ((n = fread(chunk, 1, sizeof chunk, in)) > 0)
            ipc_framer_feed(&framers[c], chunk, n, observe, &ch);
        fclose(in);
    }
    return 0;
}
