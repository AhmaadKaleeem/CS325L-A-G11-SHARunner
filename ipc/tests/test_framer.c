#include <string.h>
#include "check.h"
#include "sharunner/ipc.h"

#define A "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
#define ROOT "/tmp/sharunner/"

static char seen[1024];

/* Records one token per framed line: the parsed opcode or the reject code. */
static void record(void *ctx, ipc_err err, const char *line, size_t len) {
    static ipc_msg m;
    char tok[32];
    (void)ctx;
    if (err == IPC_OK) err = ipc_parse(IPC_CHECKER_TO_RUNNER, line, len, &m);
    if (err == IPC_OK) snprintf(tok, sizeof tok, "RUN:%u ", (unsigned)m.test);
    else snprintf(tok, sizeof tok, "E%d ", (int)err);
    strcat(seen, tok);
}

static void feed(ipc_framer *f, const char *s, size_t n) { ipc_framer_feed(f, s, n, record, 0); }
static void feeds(ipc_framer *f, const char *s) { feed(f, s, strlen(s)); }

static size_t last_len;
static int overlongs;
static void measure(void *ctx, ipc_err err, const char *line, size_t len) {
    (void)ctx, (void)line;
    if (err == IPC_ERR_OVERLONG) overlongs++;
    else last_len = len;
}

int main(void) {
    static ipc_framer f;
    static char big[IPC_MAX_FRAME + 2];
    char want[64];

    /* CT-01: a frame split at a delimiter, then two frames in one read */
    ipc_framer_init(&f);
    feeds(&f, "RUN|" A "|");
    CHECK(seen[0] == '\0');
    feeds(&f, "1|" ROOT "tests/sum-01/1.in\n");
    feeds(&f, "RUN|" A "|2|" ROOT "tests/2\nRUN|" A "|3|" ROOT "tests/3\n");
    CHECK(strcmp(seen, "RUN:1 RUN:2 RUN:3 ") == 0);

    /* CT-02: overlong, CR, NUL, missing field, bad path, unknown opcode, then valid */
    seen[0] = '\0';
    memset(big, 'X', 4096);
    feed(&f, big, 4096);
    feeds(&f, "\nRUN|" A "|1|" ROOT "tests/1\r\n");
    feed(&f, "RUN\0\n", 5);
    feeds(&f, "RUN|" A "|1\nRUN|" A "|1|/etc/x\nNOPE|x\nRUN|" A "|4|" ROOT "tests/4\n");
    snprintf(want, sizeof want, "E%d E%d E%d E%d E%d E%d RUN:4 ", IPC_ERR_OVERLONG, IPC_ERR_BYTE,
             IPC_ERR_BYTE, IPC_ERR_FIELDS, IPC_ERR_PATH, IPC_ERR_OPCODE);
    CHECK(strcmp(seen, want) == 0);

    /* limit: 4095 bytes including LF passes, 4096 does not */
    ipc_framer_init(&f);
    memset(big, 'X', sizeof big);
    feed(&f, big, IPC_MAX_FRAME - 1);
    ipc_framer_feed(&f, "\n", 1, measure, 0);
    CHECK(last_len == IPC_MAX_FRAME - 1 && overlongs == 0);
    ipc_framer_feed(&f, big, IPC_MAX_FRAME, measure, 0);
    ipc_framer_feed(&f, "\n", 1, measure, 0);
    CHECK(overlongs == 1);

    /* init drops a partial record */
    seen[0] = '\0';
    feeds(&f, "RUN|garbage");
    ipc_framer_init(&f);
    feeds(&f, "RUN|" A "|5|" ROOT "tests/5\n");
    CHECK(strcmp(seen, "RUN:5 ") == 0);
    DONE();
}
