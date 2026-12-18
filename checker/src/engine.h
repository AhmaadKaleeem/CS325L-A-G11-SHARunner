/* Verdict engine: results and verdicts of every evaluation. No threads and no I/O of its own;
 * the caller holds one mutex around every call. */
#ifndef CHECKER_ENGINE_H
#define CHECKER_ENGINE_H

#include <stdint.h>
#include "sharunner/ipc.h"

#define ENGINE_KEY_LEN IPC_KEY_LEN
#define ENGINE_TO_GUI 2 /* engine_pop: the GUI's copy of a VERDICT */

typedef struct {
    char key[ENGINE_KEY_LEN + 1];
    uint32_t total;   /* number of tests */
    uint32_t samples; /* tests 1..samples may be shown to the user */
    int trim;
} engine_problem;

/* Fills `out` with the problem chosen for submission `id`; 0 on success. */
typedef int (*engine_lookup_fn)(void *ctx, const char *id, engine_problem *out);

/* One comparison to run: tests/<key>/<test>.out against `actual`. */
typedef struct {
    char id[IPC_TOKEN_LEN + 1];
    char key[ENGINE_KEY_LEN + 1];
    uint32_t test;
    int trim;
    char actual[IPC_MAX_FRAME];
} engine_job;

typedef struct engine engine;

engine *engine_new(engine_lookup_fn lookup, void *ctx);
void engine_free(engine *g);

/* Feed one parsed runner frame (COMPILED, RES or LIMIT). Returns 1 if a comparison was queued. */
int engine_frame(engine *g, const ipc_msg *m);
/* Runner is gone: every unfinished evaluation ends as IE. */
void engine_runner_down(engine *g);

/* GUI Cancel: the id gets no further RUN or VERDICT. CANCEL_ACK STOPPED follows once no
 * comparator holds it. Unknown ids are remembered; repeats are ignored. */
void engine_cancel(engine *g, const char *id, const char *request);

/* Comparisons queued and not yet taken. */
int engine_queued(const engine *g);
/* Takes one queued comparison; 0 if none. Every taken job needs engine_compare_done. */
int engine_next_job(engine *g, engine_job *job);
/* verdict is IPC_AC, IPC_WA or IPC_IE; line is the first differing line of a WA. */
void engine_compare_done(engine *g, const char *id, int verdict, uint32_t line);

/* Takes the next frame to send; 0 if none. A VERDICT comes twice: 1 for Contest, then
 * ENGINE_TO_GUI. EVAL, TEST, RELEASE and CANCEL_ACK are for the GUI. */
int engine_pop(engine *g, ipc_msg *out);

#endif
