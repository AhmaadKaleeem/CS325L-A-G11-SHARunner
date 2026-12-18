#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "engine.h"

/* Comparison of the current test: none, waiting for the dispatcher, or with a comparator. */
enum { CMP_NONE, CMP_QUEUED, CMP_RUNNING };

typedef struct eval {
    struct eval *next;
    char id[IPC_TOKEN_LEN + 1];
    engine_problem problem;
    uint32_t test, passed;
    int cmp;
    int verdict; /* -1 while undecided; once set it never changes */
    int send_eval, send_test, send_run, send_verdict, send_gui_verdict, send_release, send_ack;
    /* the TEST event still to be sent, kept apart: the next test may already be under way */
    uint32_t reported, shown_line;
    int shown_verdict;
    char shown_path[IPC_MAX_FRAME];
    char request[IPC_TOKEN_LEN + 1]; /* set once the id is cancelled */
    /* last accepted frames, to tell an identical duplicate from a conflicting one */
    int compile;
    char bin[IPC_MAX_FRAME];
    uint32_t res_test, exit_value, ms, kb;
    int exit_kind;
    char out[IPC_MAX_FRAME];
} eval;

/* shortcut: a list searched linearly and kept for the session; a contest has few submissions. */
struct engine {
    eval *head, **tail;
    engine_lookup_fn lookup;
    void *ctx;
    int runner_down;
};

engine *engine_new(engine_lookup_fn lookup, void *ctx) {
    engine *g = calloc(1, sizeof *g);
    if (!g) return 0;
    g->tail = &g->head;
    g->lookup = lookup;
    g->ctx = ctx;
    return g;
}

void engine_free(engine *g) {
    eval *e, *next;
    if (!g) return;
    for (e = g->head; e; e = next) {
        next = e->next;
        free(e);
    }
    free(g);
}

static eval *find(engine *g, const char *id) {
    eval *e;
    for (e = g->head; e && strcmp(e->id, id) != 0; e = e->next) {}
    return e;
}

static int cancelled(const eval *e) { return e->request[0] != '\0'; }

/* The evaluation is over and no comparator holds it. */
static void announce(eval *e) {
    if (cancelled(e)) e->send_ack = 1; /* STOPPED releases the leases by itself */
    else e->send_verdict = e->send_gui_verdict = e->send_release = 1;
}

static eval *add(engine *g, const char *id) {
    eval *e = calloc(1, sizeof *e);
    if (!e) return 0;
    strcpy(e->id, id);
    e->verdict = -1;
    *g->tail = e;
    g->tail = &e->next;
    return e;
}

/* Records the outcome of the current test for the GUI, once. Output and line number are passed on
 * only for sample tests: a hidden test's output could echo its input. */
static void report(eval *e, int verdict, uint32_t line) {
    int sample;
    if (e->test == 0 || e->reported == e->test || e->send_run) return; /* never started */
    sample = e->test <= e->problem.samples;
    e->reported = e->test;
    e->send_test = 1;
    e->shown_verdict = verdict;
    e->shown_line = sample ? line : 0;
    strcpy(e->shown_path, sample && e->res_test == e->test ? e->out : "-");
}

static void decide(eval *e, int verdict) {
    if (e->verdict >= 0) return;
    report(e, verdict, 0);
    e->verdict = verdict;
    e->send_run = 0;
    if (e->cmp == CMP_QUEUED) e->cmp = CMP_NONE;
    if (e->cmp == CMP_NONE) announce(e); /* else after the running comparator ends */
}

static void next_test(eval *e) {
    e->test++;
    e->send_run = 1;
}

static void compiled(engine *g, const ipc_msg *m) {
    eval *e = find(g, m->id);
    if (e) {
        if (m->compile != e->compile || strcmp(m->path, e->bin) != 0) decide(e, IPC_IE);
        return;
    }
    e = add(g, m->id);
    if (!e) return; /* out of memory: Contest's fallback IE covers this id */
    e->send_eval = 1;
    e->compile = m->compile;
    strcpy(e->bin, m->path);

    /* looked up even for a compile error, so the GUI can say which problem it was */
    if (g->lookup(g->ctx, e->id, &e->problem) != 0) e->problem.total = 0;

    if (m->compile == IPC_COMPILE_CE) decide(e, IPC_CE);
    else if (e->problem.total == 0) decide(e, IPC_IE);
    else if (g->runner_down) decide(e, IPC_IE);
    else next_test(e);
}

static int result(eval *e, const ipc_msg *m) {
    if (e->res_test && m->test == e->res_test) {
        if (m->exit_kind != e->exit_kind || m->exit_value != e->exit_value || m->ms != e->ms ||
            m->kb != e->kb || strcmp(m->path, e->out) != 0)
            decide(e, IPC_IE);
        return 0;
    }
    if (m->test != e->test) return 0; /* stale or never requested */
    e->res_test = m->test;
    e->exit_kind = m->exit_kind;
    e->exit_value = m->exit_value;
    e->ms = m->ms;
    e->kb = m->kb;
    strcpy(e->out, m->path);

    if (m->exit_kind == IPC_EXIT_TLE) decide(e, IPC_TLE);
    else if (m->exit_kind == IPC_EXIT_MLE) decide(e, IPC_MLE);
    else if (m->exit_kind == IPC_EXIT_IE) decide(e, IPC_IE);
    else if (m->exit_kind == IPC_EXIT_SIGNAL || m->exit_value != 0) decide(e, IPC_RE);
    else if (strcmp(m->path, "-") == 0) decide(e, IPC_IE);
    else {
        e->cmp = CMP_QUEUED;
        return 1;
    }
    return 0;
}

int engine_frame(engine *g, const ipc_msg *m) {
    eval *e;
    if (m->op == IPC_COMPILED) {
        compiled(g, m);
        return 0;
    }
    e = find(g, m->id);
    if (!e || e->verdict >= 0) return 0;
    if (m->op == IPC_RES) return result(e, m);
    if (m->op == IPC_LIMIT && m->test == e->test && e->cmp == CMP_NONE)
        decide(e, m->limit == IPC_LIMIT_TLE ? IPC_TLE : IPC_MLE);
    return 0;
}

void engine_runner_down(engine *g) {
    eval *e;
    g->runner_down = 1;
    for (e = g->head; e; e = e->next) decide(e, IPC_IE);
}

void engine_cancel(engine *g, const char *id, const char *request) {
    eval *e = find(g, id);
    if (!e && !(e = add(g, id))) return;
    if (cancelled(e)) return;
    strcpy(e->request, request);
    e->send_eval = e->send_test = e->send_run = 0;
    e->send_verdict = e->send_gui_verdict = e->send_release = 0;
    if (e->verdict < 0) e->verdict = IPC_IE; /* closes the evaluation; never sent */
    if (e->cmp == CMP_QUEUED) e->cmp = CMP_NONE;
    if (e->cmp == CMP_NONE) announce(e);
}

int engine_queued(const engine *g) {
    const eval *e;
    int n = 0;
    for (e = g->head; e; e = e->next) n += e->cmp == CMP_QUEUED;
    return n;
}

int engine_next_job(engine *g, engine_job *job) {
    eval *e;
    for (e = g->head; e && e->cmp != CMP_QUEUED; e = e->next) {}
    if (!e) return 0;
    e->cmp = CMP_RUNNING;
    strcpy(job->id, e->id);
    strcpy(job->key, e->problem.key);
    job->test = e->test;
    job->trim = e->problem.trim;
    strcpy(job->actual, e->out);
    return 1;
}

void engine_compare_done(engine *g, const char *id, int verdict, uint32_t line) {
    eval *e = find(g, id);
    if (!e || e->cmp != CMP_RUNNING) return;
    e->cmp = CMP_NONE;
    if (e->verdict >= 0) announce(e); /* decided meanwhile: this report is discarded */
    else if (verdict == IPC_WA) {
        report(e, IPC_WA, line);
        decide(e, IPC_WA);
    } else if (verdict != IPC_AC)
        decide(e, IPC_IE);
    else {
        report(e, IPC_AC, 0);
        if (++e->passed == e->problem.total) decide(e, IPC_AC);
        else next_test(e);
    }
}

int engine_pop(engine *g, ipc_msg *out) {
    eval *e;
    for (e = g->head; e; e = e->next) {
        if (!e->send_eval && !e->send_test && !e->send_run && !e->send_verdict &&
            !e->send_gui_verdict && !e->send_release && !e->send_ack)
            continue;
        memset(out, 0, sizeof *out);
        strcpy(out->id, e->id);
        if (e->send_eval) {
            e->send_eval = 0;
            out->op = IPC_EVAL;
            strcpy(out->key, e->problem.total ? e->problem.key : "-");
            out->total = e->problem.total;
        } else if (e->send_test) {
            e->send_test = 0;
            out->op = IPC_TEST_DONE;
            out->test = e->reported;
            out->verdict = e->shown_verdict;
            out->line = e->shown_line;
            strcpy(out->path, e->shown_path);
        } else if (e->send_run) {
            e->send_run = 0;
            out->op = IPC_RUN;
            out->test = e->test;
            snprintf(out->path, sizeof out->path, "/tmp/sharunner/tests/%s/%u.in",
                     e->problem.key, (unsigned)e->test);
        } else if (e->send_verdict || e->send_gui_verdict) {
            int gui = !e->send_verdict; /* Contest's first */
            if (gui) e->send_gui_verdict = 0;
            else e->send_verdict = 0;
            out->op = IPC_VERDICT;
            out->verdict = e->verdict;
            out->passed = e->passed;
            /* a compile error is decided before any test is planned: 0/0 */
            out->total = e->verdict == IPC_CE ? 0 : e->problem.total;
            return gui ? ENGINE_TO_GUI : 1;
        } else if (e->send_release) {
            e->send_release = 0;
            out->op = IPC_RELEASE;
        } else {
            e->send_ack = 0;
            out->op = IPC_CANCEL_ACK;
            strcpy(out->request, e->request);
            out->ack = IPC_ACK_STOPPED;
        }
        return 1;
    }
    return 0;
}
