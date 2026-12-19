/* sha-score: stateless-pipe ICPC scoring helper (G11-S-M1).
 * Protocol (proposed, DEC-15):
 *   Input:
 *     SCORE|<id>|<problem>|<team>|<verdict>|<elapsed_ms>\n
 *     STANDINGS\n
 *     QUIT\n
 *   Output per request:
 *     Zero or more: ROW|<rank>|<team>|<solved>|<penalty_min>|<last_ac_ms>|<probs>\n
 *       where <probs> is '-' or comma-separated <key>:<AC|WA>:<wrong>:<solve_min>
 *     Terminated by: DONE|<id>|<applied>\n (or DONE|-|0\n for STANDINGS)
 */
#include "score.h"

#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int parse_u64(const char *s, uint64_t *out)
{
    if (!s || s[0] == '\0')
        return -1;
    for (const char *p = s; *p; p++) {
        if (*p < '0' || *p > '9')
            return -1;
    }
    errno = 0;
    char *end = NULL;
    unsigned long long v = strtoull(s, &end, 10);
    if (errno != 0 || !end || *end != '\0')
        return -1;
    *out = (uint64_t)v;
    return 0;
}

static void emit_standings(score_state *st, const char *id, int applied)
{
    size_t n = 0;
    const score_row *rows = score_standings(st, &n);
    for (size_t i = 0; i < n; i++) {
        const score_row *r = &rows[i];
        printf("ROW|%u|%s|%u|%" PRIu64 "|%" PRIu64 "|",
               r->rank, r->team, r->solved, r->penalty_min, r->last_ac_ms);
        if (r->nprobs == 0) {
            putchar('-');
        } else {
            for (size_t j = 0; j < r->nprobs; j++) {
                const score_prob_cell *c = &r->probs[j];
                if (j > 0)
                    putchar(',');
                printf("%s:%s:%u:%" PRIu64,
                       c->problem,
                       c->solved ? "AC" : "WA",
                       c->wrong_attempts,
                       (uint64_t)(c->solved ? (c->solve_ms / 60000ULL) : 0ULL));
            }
        }
        putchar('\n');
    }
    printf("DONE|%s|%d\n", id ? id : "-", applied);
    fflush(stdout);
}

int main(void)
{
    score_state *st = score_create();
    if (!st)
        return 1;

    char line[4096];
    while (fgets(line, sizeof(line), stdin)) {
        size_t len = strlen(line);
        if (len > 0 && line[len - 1] == '\n')
            line[--len] = '\0';
        if (len > 0 && line[len - 1] == '\r')
            line[--len] = '\0';
        if (len == 0)
            continue;

        if (strcmp(line, "QUIT") == 0)
            break;

        if (strcmp(line, "STANDINGS") == 0) {
            emit_standings(st, "-", 0);
            continue;
        }

        /* Split up to 6 pipe-separated fields for SCORE|id|problem|team|verdict|elapsed_ms. */
        char *fields[7];
        size_t nf = 0;
        char *p = line;
        fields[nf++] = p;
        while ((p = strchr(p, '|')) != NULL && nf < 7) {
            *p++ = '\0';
            fields[nf++] = p;
        }

        if (nf == 6 && strcmp(fields[0], "SCORE") == 0) {
            uint64_t ms = 0;
            int applied = 0;
            if (parse_u64(fields[5], &ms) == 0 &&
                score_apply(st, fields[1], fields[2], fields[3], fields[4], ms, &applied) == 0) {
                emit_standings(st, fields[1], applied);
            } else {
                printf("ERR|%s|invalid\n", fields[1]);
                fflush(stdout);
            }
        } else {
            printf("ERR|-|malformed\n");
            fflush(stdout);
        }
    }

    score_destroy(st);
    return 0;
}
