/* Pure ICPC scoring core (G11-S-M1). */
#ifndef SHARUNNER_SCORE_H
#define SHARUNNER_SCORE_H

#include <stddef.h>
#include <stdint.h>

#define SCORE_NAME_LEN 64
#define SCORE_ID_LEN 64

typedef struct {
    char problem[SCORE_NAME_LEN + 1];
    int solved;
    uint32_t wrong_attempts;
    uint64_t solve_ms;
} score_prob_cell;

typedef struct {
    uint32_t rank;
    char team[SCORE_NAME_LEN + 1];
    uint32_t solved;
    uint64_t penalty_min;
    uint64_t last_ac_ms;
    size_t nprobs;
    const score_prob_cell *probs;
} score_row;

typedef struct score_state score_state;

score_state *score_create(void);
void score_destroy(score_state *st);

/* Apply one verdict event. Sets *applied_out to 1 if new, 0 if duplicate id.
 * Returns 0 on success, -1 on invalid input. */
int score_apply(score_state *st, const char *id, const char *problem,
                const char *team, const char *verdict, uint64_t elapsed_ms,
                int *applied_out);

/* Return sorted standings rows owned by st until the next score_apply or destroy. */
const score_row *score_standings(score_state *st, size_t *out_count);

#endif
