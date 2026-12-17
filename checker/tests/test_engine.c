/* Verdict engine: wire lines in, wire lines out (CT-03, CT-04 and the failure rules). */
#include <stdio.h>
#include <string.h>
#include "engine.h"

static int failures;
#define CHECK(c) ((c) ? (void)0 : (void)(failures++, printf("FAIL line %d: %s\n", __LINE__, #c)))

#define A "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
#define B "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb"
#define OK(id) "COMPILED|" id "|OK|/tmp/sharunner/run/" id "/program"
#define RES(id, n, st) "RES|" id "|" n "|" st "|12|1536|/tmp/sharunner/run/" id "/test-" n ".out"
#define RUN(id, n) "RUN|" id "|" n "|/tmp/sharunner/tests/sum-01/" n ".in\n"
#define VERDICT(id, v, r) "VERDICT|" id "|" v "|" r "\n"
#define RELEASE(id) "RELEASE|" id "\n"
#define REQ "dddddddddddddddddddddddddddddddd"
#define ACK(id) "CANCEL_ACK|" id "|" REQ "|STOPPED\n"

static uint32_t tests;
static int lookup(void *ctx, const char *id, engine_problem *out) {
    (void)ctx, (void)id;
    if (!tests) return -1;
    strcpy(out->key, "sum-01");
    out->total = tests;
    out->trim = 1;
    return 0;
}

static engine *fresh(uint32_t n) {
    static engine *g;
    engine_free(g);
    tests = n;
    return g = engine_new(lookup, 0);
}

static int feed(engine *g, const char *line) {
    static ipc_msg m;
    CHECK(ipc_parse(IPC_RUNNER_TO_CHECKER, line, strlen(line), &m) == IPC_OK);
    return engine_frame(g, &m);
}

/* Everything the engine wants to send, as wire text. */
static const char *sent(engine *g) {
    static char all[4096], one[IPC_MAX_FRAME + 1];
    static ipc_msg m;
    size_t len, used = 0;
    all[0] = '\0';
    while (engine_pop(g, &m)) {
        ipc_channel ch = m.op == IPC_RUN ? IPC_CHECKER_TO_RUNNER
                       : m.op == IPC_VERDICT ? IPC_CHECKER_TO_CONTEST : IPC_CHECKER_TO_GUI; /* RELEASE, CANCEL_ACK */
        CHECK(ipc_format(ch, &m, one, sizeof one, &len) == IPC_OK);
        memcpy(all + used, one, len);
        all[used += len] = '\0';
    }
    return all;
}
#define SENT(g, text) CHECK(strcmp(sent(g), text) == 0)

static void compare(engine *g, int verdict) {
    static engine_job j;
    if (!engine_next_job(g, &j)) CHECK(!"no job");
    else engine_compare_done(g, j.id, verdict);
}

int main(void) {
    static engine_job j;
    engine *g;

    /* two tests, both equal: AC once, duplicates change nothing (CT-03) */
    g = fresh(2);
    CHECK(feed(g, OK(A)) == 0);
    SENT(g, RUN(A, "1"));
    feed(g, OK(A));
    SENT(g, "");
    CHECK(feed(g, RES(A, "1", "EXIT:0")) == 1);
    CHECK(feed(g, RES(A, "1", "EXIT:0")) == 0);
    SENT(g, "");
    CHECK(engine_next_job(g, &j) && strcmp(j.actual, "/tmp/sharunner/run/" A "/test-1.out") == 0);
    CHECK(j.test == 1 && j.trim && strcmp(j.key, "sum-01") == 0 && strcmp(j.id, A) == 0);
    CHECK(!engine_next_job(g, &j));
    engine_compare_done(g, A, IPC_AC);
    SENT(g, RUN(A, "2"));
    feed(g, RES(A, "2", "EXIT:0"));
    compare(g, IPC_AC);
    SENT(g, VERDICT(A, "AC", "2/2") RELEASE(A));
    feed(g, RES(A, "2", "EXIT:0"));
    feed(g, OK(A));
    engine_runner_down(g);
    SENT(g, "");

    /* first failure ends the evaluation (CT-04) */
    {
        static const struct { const char *line, *out; } cases[] = {
            {RES(A, "1", "EXIT:3"), VERDICT(A, "RE", "0/2") RELEASE(A)},
            {RES(A, "1", "SIG:11"), VERDICT(A, "RE", "0/2") RELEASE(A)},
            {RES(A, "1", "TLE"), VERDICT(A, "TLE", "0/2") RELEASE(A)},
            {RES(A, "1", "MLE"), VERDICT(A, "MLE", "0/2") RELEASE(A)},
            {RES(A, "1", "IE"), VERDICT(A, "IE", "0/2") RELEASE(A)},
            {"LIMIT|" A "|1|TLE", VERDICT(A, "TLE", "0/2") RELEASE(A)},
            {"RES|" A "|1|EXIT:0|1|1|-", VERDICT(A, "IE", "0/2") RELEASE(A)},
        };
        size_t i;
        for (i = 0; i < sizeof cases / sizeof *cases; i++) {
            g = fresh(2);
            feed(g, OK(A));
            sent(g);
            CHECK(feed(g, cases[i].line) == 0);
            SENT(g, cases[i].out);
            feed(g, RES(A, "1", "EXIT:0")); /* late result after the verdict */
            SENT(g, "");
        }
    }
    g = fresh(2);
    feed(g, "COMPILED|" A "|CE|-");
    SENT(g, VERDICT(A, "CE", "0/0") RELEASE(A));
    g = fresh(0); /* unknown problem or empty inventory */
    feed(g, OK(A));
    SENT(g, VERDICT(A, "IE", "0/0") RELEASE(A));

    /* wrong answer, and a comparator that could not decide */
    g = fresh(2);
    feed(g, OK(A));
    feed(g, RES(A, "1", "EXIT:0"));
    compare(g, IPC_WA);
    SENT(g, VERDICT(A, "WA", "0/2") RELEASE(A));
    g = fresh(2);
    feed(g, OK(A));
    feed(g, RES(A, "1", "EXIT:0"));
    compare(g, IPC_IE);
    SENT(g, VERDICT(A, "IE", "0/2") RELEASE(A));

    /* stale, unknown and conflicting input */
    g = fresh(2);
    feed(g, RES(A, "1", "EXIT:0"));
    SENT(g, "");
    feed(g, OK(A));
    sent(g);
    feed(g, RES(A, "2", "EXIT:0")); /* not the outstanding test */
    feed(g, "LIMIT|" A "|2|TLE");
    SENT(g, "");
    feed(g, "COMPILED|" A "|CE|-");
    SENT(g, VERDICT(A, "IE", "0/2") RELEASE(A));

    /* a verdict decided during a comparison waits for it, then ignores its report */
    g = fresh(2);
    feed(g, OK(A));
    sent(g);
    feed(g, RES(A, "1", "EXIT:0"));
    CHECK(engine_next_job(g, &j));
    feed(g, RES(A, "1", "EXIT:1")); /* conflicting duplicate */
    SENT(g, "");
    engine_compare_done(g, A, IPC_AC);
    SENT(g, VERDICT(A, "IE", "0/2") RELEASE(A));

    /* Runner failure: every unfinished id gets exactly one IE (CT-08) */
    g = fresh(1);
    feed(g, OK(A));
    feed(g, OK(B));
    sent(g);
    feed(g, RES(B, "1", "EXIT:0")); /* queued, not yet taken */
    engine_runner_down(g);
    engine_runner_down(g);
    CHECK(!engine_next_job(g, &j));
    SENT(g, VERDICT(A, "IE", "0/1") RELEASE(A) VERDICT(B, "IE", "0/1") RELEASE(B));

    /* Cancel while waiting for a result: acknowledged at once, nothing else ever (CT-05) */
    g = fresh(2);
    feed(g, OK(A));
    sent(g);
    engine_cancel(g, A, REQ);
    SENT(g, ACK(A));
    engine_cancel(g, A, REQ);
    feed(g, RES(A, "1", "EXIT:0"));
    feed(g, OK(A));
    engine_runner_down(g);
    SENT(g, "");

    /* Cancel before anything is known, and before the RUN was sent */
    g = fresh(2);
    engine_cancel(g, A, REQ);
    SENT(g, ACK(A));
    CHECK(feed(g, OK(A)) == 0);
    SENT(g, "");
    g = fresh(2);
    feed(g, OK(A));
    engine_cancel(g, A, REQ);
    SENT(g, ACK(A));

    /* queued comparison is dropped; a running one delays the acknowledgment */
    g = fresh(2);
    feed(g, OK(A));
    sent(g);
    feed(g, RES(A, "1", "EXIT:0"));
    CHECK(engine_queued(g) == 1);
    engine_cancel(g, A, REQ);
    CHECK(engine_queued(g) == 0 && !engine_next_job(g, &j));
    SENT(g, ACK(A));
    g = fresh(2);
    feed(g, OK(A));
    sent(g);
    feed(g, RES(A, "1", "EXIT:0"));
    CHECK(engine_next_job(g, &j) && engine_queued(g) == 0);
    engine_cancel(g, A, REQ);
    SENT(g, "");
    engine_compare_done(g, A, IPC_AC);
    SENT(g, ACK(A));

    /* a decided but unsent verdict is dropped; a finished id is still acknowledged */
    g = fresh(2);
    feed(g, "COMPILED|" A "|CE|-");
    engine_cancel(g, A, REQ);
    SENT(g, ACK(A));
    g = fresh(2);
    feed(g, "COMPILED|" A "|CE|-");
    sent(g);
    engine_cancel(g, A, REQ);
    SENT(g, ACK(A));

    engine_free(fresh(0));
    return failures != 0;
}
