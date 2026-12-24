/* SHA Runner shared IPC library. Wire rules: docs/ipc-protocol.md. */
#ifndef SHARUNNER_IPC_H
#define SHARUNNER_IPC_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define IPC_MAX_FRAME 4095 /* bytes, including LF */
#define IPC_TOKEN_LEN 32
#define IPC_KEY_LEN 64 /* problem name */
#define IPC_QUEUE_DEPTH 16

typedef enum {
    IPC_OK = 0,
    IPC_ERR_OVERLONG, IPC_ERR_BYTE, IPC_ERR_OPCODE, IPC_ERR_CHANNEL,
    IPC_ERR_FIELDS, IPC_ERR_VALUE, IPC_ERR_PATH, IPC_ERR_SPACE,
    IPC_ERR_AGAIN, IPC_ERR_INTR, IPC_ERR_EOF, IPC_ERR_IO,
    IPC_ERR_FULL, IPC_ERR_TIMEOUT, IPC_ERR_BROKEN
} ipc_err;

/* Direction of one link. A frame is accepted only on the links that carry it. */
typedef enum {
    IPC_CONTEST_TO_RUNNER, IPC_RUNNER_TO_CHECKER,
    IPC_CHECKER_TO_RUNNER, IPC_CHECKER_TO_CONTEST,
    IPC_GUI_TO_CONTEST, IPC_GUI_TO_RUNNER, IPC_GUI_TO_CHECKER,
    IPC_CONTEST_TO_GUI, IPC_RUNNER_TO_GUI, IPC_CHECKER_TO_GUI,
    IPC_CHANNEL_COUNT
} ipc_channel;

typedef enum {
    IPC_SUB, IPC_COMPILED, IPC_RES, IPC_RUN, IPC_VERDICT, IPC_LIMIT,
    IPC_READY, IPC_STOPPED, IPC_SERVICE_DOWN, IPC_START, IPC_CANCEL,
    IPC_CUSTOM, IPC_CANCEL_ACK, IPC_CLEANUP, IPC_CUSTOM_RESULT,
    IPC_CUSTOM_CE, IPC_QUEUE_STATUS, IPC_RELEASE, IPC_EVAL, IPC_TEST_DONE,
    IPC_CUSTOM_COMPILED, IPC_SUBMIT, IPC_DURATION,
    IPC_OP_COUNT
} ipc_op;

/* Each enum follows the order of its wire words. */
enum { IPC_LANG_C, IPC_LANG_CPP, IPC_LANG_PYTHON };
enum { IPC_COMPILE_OK, IPC_COMPILE_CE };
enum { IPC_AC, IPC_WA, IPC_TLE, IPC_MLE, IPC_RE, IPC_CE, IPC_IE };
enum { IPC_LIMIT_TLE, IPC_LIMIT_MLE };
enum { IPC_ROLE_RUNNER, IPC_ROLE_CHECKER, IPC_ROLE_CONTEST };
enum { IPC_DOWN_EXIT, IPC_DOWN_START, IPC_DOWN_TIMEOUT, IPC_DOWN_PROTOCOL };
enum { IPC_ACK_ACCEPTED, IPC_ACK_TOO_LATE, IPC_ACK_UNKNOWN, IPC_ACK_STOPPED };
enum { IPC_CLEAN_TERMINATING, IPC_CLEAN_CLEANED, IPC_CLEAN_FAILED };
enum { IPC_EXIT_CODE, IPC_EXIT_SIGNAL, IPC_EXIT_TLE, IPC_EXIT_MLE, IPC_EXIT_IE, IPC_EXIT_OLE };

/* One decoded frame. Members not used by `op` are zero after ipc_parse:
 *   SUB: id lang path tl_ms ml_kb           COMPILED: id compile path
 *   RES: id test exit_* ms kb path          RUN: id test path
 *   VERDICT: id verdict passed total        LIMIT: id test limit
 *   READY, STOPPED, START: session         SERVICE_DOWN: session role reason
 *   CANCEL: id request                      CUSTOM: id lang path path2 tl_ms ml_kb
 *   CANCEL_ACK: id request ack              CLEANUP: id test cleanup reaped remaining
 *   CUSTOM_RESULT: id exit_* ms kb path     CUSTOM_CE: id path
 *   QUEUE_STATUS: pending active            RELEASE: id
 *   EVAL: id key total                      TEST: id test verdict line path
 *   DURATION: session ms */
typedef struct {
    ipc_op op;
    char id[IPC_TOKEN_LEN + 1];
    char session[IPC_TOKEN_LEN + 1];
    char request[IPC_TOKEN_LEN + 1];
    int lang, compile, verdict, limit, role, reason, ack, cleanup;
    int exit_kind;
    uint32_t exit_value;
    uint32_t test, tl_ms, ml_kb, ms, kb, passed, total;
    uint32_t reaped, remaining, pending, active;
    char key[IPC_KEY_LEN + 1]; /* "-" if unknown */
    char team[IPC_KEY_LEN + 1]; /* SUBMIT team */
    uint32_t line;             /* first differing line of a WA, else 0 */
    char path[IPC_MAX_FRAME];  /* src, bin, out, in or diagnostics; "-" if none */
    char path2[IPC_MAX_FRAME]; /* CUSTOM input */
} ipc_msg;

/* `line` excludes the LF. `out` is unspecified on error. */
ipc_err ipc_parse(ipc_channel ch, const char *line, size_t len, ipc_msg *out);
/* Writes one LF-terminated frame and validates it with ipc_parse. */
ipc_err ipc_format(ipc_channel ch, const ipc_msg *m, char *buf, size_t cap, size_t *len);

/* Splits a byte stream into lines. */
typedef struct {
    char buf[IPC_MAX_FRAME];
    size_t len;
    int discarding;
} ipc_framer;

/* err is IPC_OK with a line, or IPC_ERR_OVERLONG with line == NULL.
 * `line` is not NUL-terminated and is valid only during the call: copy what you keep. */
typedef void (*ipc_line_fn)(void *ctx, ipc_err err, const char *line, size_t len);

void ipc_framer_init(ipc_framer *f); /* also drops a partial record */
void ipc_framer_feed(ipc_framer *f, const char *data, size_t n, ipc_line_fn cb, void *ctx);

/* Ordered output queue. One owner thread. */
typedef long (*ipc_write_fn)(int fd, const void *buf, size_t n); /* write(2) contract */
typedef int64_t (*ipc_clock_fn)(void);                           /* monotonic ms */

typedef struct {
    int fd, broken;
    size_t head, count;
    ipc_write_fn write_fn;
    ipc_clock_fn clock_fn;
    struct {
        size_t len;
        int64_t deadline;
        char data[IPC_MAX_FRAME];
    } slot[IPC_QUEUE_DEPTH];
} ipc_writer;

void ipc_writer_init(ipc_writer *w, int fd, ipc_write_fn write_fn, ipc_clock_fn clock_fn);
ipc_err ipc_writer_push(ipc_writer *w, const char *frame, size_t len, int deadline_ms);
/* IPC_OK when drained, IPC_ERR_AGAIN: poll for POLLOUT, TIMEOUT/BROKEN are final. */
ipc_err ipc_writer_flush(ipc_writer *w);
int ipc_writer_pending(const ipc_writer *w);
/* poll() timeout for the oldest frame: -1 if idle. Flush again when it expires. */
int ipc_writer_timeout_ms(const ipc_writer *w);
int ipc_writer_fd(const ipc_writer *w);

/* POSIX only (fifo.c). */
ipc_err ipc_fifo_open(const char *path, int *fd);
ipc_err ipc_read(int fd, ipc_framer *f, ipc_line_fn cb, void *ctx);
long ipc_write(int fd, const void *buf, size_t n); /* makes fd non-blocking */
int64_t ipc_now_ms(void);

#ifdef __cplusplus
}
#endif
#endif
