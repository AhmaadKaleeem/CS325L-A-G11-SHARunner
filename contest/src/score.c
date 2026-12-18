#include "score.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    char team[SCORE_NAME_LEN + 1];
    uint32_t solved;
    uint64_t penalty_min;
    uint64_t last_ac_ms;
    score_prob_cell *probs;
    size_t nprobs;
    size_t cap_probs;
} team_rec;

struct score_state {
    char (*seen_ids)[SCORE_ID_LEN + 1];
    size_t nids;
    size_t cap_ids;
    size_t *id_buckets; /* 0 = empty, else index+1 into seen_ids */
    size_t nbuckets;

    team_rec *teams;
    size_t nteams;
    size_t cap_teams;

    score_row *snapshot;
    size_t cap_snapshot;
};

static int valid_token(const char *s, size_t max_len)
{
    if (!s || s[0] == '\0')
        return 0;
    size_t len = strlen(s);
    if (len > max_len)
        return 0;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c == '|' || c == '\n' || c == '\r' || c < 0x20 || c == 0x7f)
            return 0;
    }
    return 1;
}

static int is_eligible_wrong(const char *verdict)
{
    return strcmp(verdict, "WA") == 0 ||
           strcmp(verdict, "TLE") == 0 ||
           strcmp(verdict, "MLE") == 0 ||
           strcmp(verdict, "RE") == 0;
}

static int is_known_verdict(const char *verdict)
{
    return strcmp(verdict, "AC") == 0 ||
           is_eligible_wrong(verdict) ||
           strcmp(verdict, "CE") == 0 ||
           strcmp(verdict, "IE") == 0;
}

score_state *score_create(void)
{
    return calloc(1, sizeof(score_state));
}

void score_destroy(score_state *st)
{
    if (!st)
        return;
    for (size_t i = 0; i < st->nteams; i++)
        free(st->teams[i].probs);
    free(st->teams);
    free(st->seen_ids);
    free(st->id_buckets);
    free(st->snapshot);
    free(st);
}

static uint64_t fnv1a(const char *s)
{
    uint64_t h = 14695981039346656037ULL;
    for (; *s; s++) {
        h ^= (unsigned char)*s;
        h *= 1099511628211ULL;
    }
    return h;
}

static int rehash_ids(score_state *st, size_t new_nbuckets)
{
    size_t *nb = calloc(new_nbuckets, sizeof(*nb));
    if (!nb)
        return -1;
    size_t mask = new_nbuckets - 1;
    for (size_t i = 0; i < st->nids; i++) {
        size_t pos = (size_t)fnv1a(st->seen_ids[i]) & mask;
        while (nb[pos] != 0)
            pos = (pos + 1) & mask;
        nb[pos] = i + 1;
    }
    free(st->id_buckets);
    st->id_buckets = nb;
    st->nbuckets = new_nbuckets;
    return 0;
}

static int has_seen_id(const score_state *st, const char *id)
{
    if (st->nbuckets == 0)
        return 0;
    size_t mask = st->nbuckets - 1;
    size_t pos = (size_t)fnv1a(id) & mask;
    while (st->id_buckets[pos] != 0) {
        size_t idx = st->id_buckets[pos] - 1;
        if (strcmp(st->seen_ids[idx], id) == 0)
            return 1;
        pos = (pos + 1) & mask;
    }
    return 0;
}

static int record_id(score_state *st, const char *id)
{
    if ((st->nids + 1) * 2 >= st->nbuckets) {
        size_t ncap = st->nbuckets ? st->nbuckets * 2 : 128;
        if (rehash_ids(st, ncap) != 0)
            return -1;
    }
    if (st->nids == st->cap_ids) {
        size_t ncap = st->cap_ids ? st->cap_ids * 2 : 64;
        char (*p)[SCORE_ID_LEN + 1] = realloc(st->seen_ids, ncap * sizeof(*p));
        if (!p)
            return -1;
        st->seen_ids = p;
        st->cap_ids = ncap;
    }
    snprintf(st->seen_ids[st->nids], SCORE_ID_LEN + 1, "%s", id);
    size_t mask = st->nbuckets - 1;
    size_t pos = (size_t)fnv1a(id) & mask;
    while (st->id_buckets[pos] != 0)
        pos = (pos + 1) & mask;
    st->id_buckets[pos] = st->nids + 1;
    st->nids++;
    return 0;
}

static team_rec *find_or_add_team(score_state *st, const char *team)
{
    for (size_t i = 0; i < st->nteams; i++) {
        if (strcmp(st->teams[i].team, team) == 0)
            return &st->teams[i];
    }
    if (st->nteams == st->cap_teams) {
        size_t ncap = st->cap_teams ? st->cap_teams * 2 : 16;
        team_rec *p = realloc(st->teams, ncap * sizeof(*p));
        if (!p)
            return NULL;
        st->teams = p;
        st->cap_teams = ncap;
    }
    team_rec *t = &st->teams[st->nteams++];
    memset(t, 0, sizeof(*t));
    snprintf(t->team, sizeof(t->team), "%s", team);
    return t;
}

static score_prob_cell *find_or_add_prob(team_rec *t, const char *problem)
{
    for (size_t i = 0; i < t->nprobs; i++) {
        if (strcmp(t->probs[i].problem, problem) == 0)
            return &t->probs[i];
    }
    if (t->nprobs == t->cap_probs) {
        size_t ncap = t->cap_probs ? t->cap_probs * 2 : 8;
        score_prob_cell *p = realloc(t->probs, ncap * sizeof(*p));
        if (!p)
            return NULL;
        t->probs = p;
        t->cap_probs = ncap;
    }
    score_prob_cell *c = &t->probs[t->nprobs++];
    memset(c, 0, sizeof(*c));
    snprintf(c->problem, sizeof(c->problem), "%s", problem);
    return c;
}

int score_apply(score_state *st, const char *id, const char *problem,
                const char *team, const char *verdict, uint64_t elapsed_ms,
                int *applied_out)
{
    if (!st || !applied_out)
        return -1;
    *applied_out = 0;

    if (!valid_token(id, SCORE_ID_LEN) ||
        !valid_token(problem, SCORE_NAME_LEN) ||
        !valid_token(team, SCORE_NAME_LEN) ||
        !verdict || !is_known_verdict(verdict))
        return -1;

    if (has_seen_id(st, id))
        return 0;

    if (record_id(st, id) != 0)
        return -1;

    *applied_out = 1;

    team_rec *t = find_or_add_team(st, team);
    if (!t)
        return -1;
    score_prob_cell *c = find_or_add_prob(t, problem);
    if (!c)
        return -1;

    /* Ignore attempts after the problem is already solved. */
    if (c->solved)
        return 0;

    if (strcmp(verdict, "AC") == 0) {
        c->solved = 1;
        c->solve_ms = elapsed_ms;
        t->solved++;
        t->penalty_min += (elapsed_ms / 60000ULL) + (uint64_t)c->wrong_attempts * 20ULL;
        if (elapsed_ms > t->last_ac_ms)
            t->last_ac_ms = elapsed_ms;
    } else if (is_eligible_wrong(verdict)) {
        c->wrong_attempts++;
    }
    /* CE and IE are recorded as non-penalized. */
    return 0;
}

static int cmp_row_rank_keys(const score_row *a, const score_row *b)
{
    if (a->solved != b->solved)
        return (a->solved > b->solved) ? -1 : 1;
    if (a->penalty_min != b->penalty_min)
        return (a->penalty_min < b->penalty_min) ? -1 : 1;
    if (a->last_ac_ms != b->last_ac_ms)
        return (a->last_ac_ms < b->last_ac_ms) ? -1 : 1;
    return 0;
}

static int cmp_rows(const void *pa, const void *pb)
{
    const score_row *a = (const score_row *)pa;
    const score_row *b = (const score_row *)pb;
    int r = cmp_row_rank_keys(a, b);
    if (r != 0)
        return r;
    return strcmp(a->team, b->team);
}

const score_row *score_standings(score_state *st, size_t *out_count)
{
    if (!st || !out_count)
        return NULL;
    *out_count = st->nteams;
    if (st->nteams == 0)
        return NULL;

    if (st->nteams > st->cap_snapshot) {
        score_row *p = realloc(st->snapshot, st->nteams * sizeof(*p));
        if (!p) {
            *out_count = 0;
            return NULL;
        }
        st->snapshot = p;
        st->cap_snapshot = st->nteams;
    }

    for (size_t i = 0; i < st->nteams; i++) {
        score_row *r = &st->snapshot[i];
        memset(r, 0, sizeof(*r));
        snprintf(r->team, sizeof(r->team), "%s", st->teams[i].team);
        r->solved = st->teams[i].solved;
        r->penalty_min = st->teams[i].penalty_min;
        r->last_ac_ms = st->teams[i].last_ac_ms;
        r->nprobs = st->teams[i].nprobs;
        r->probs = st->teams[i].probs;
    }

    qsort(st->snapshot, st->nteams, sizeof(score_row), cmp_rows);

    for (size_t i = 0; i < st->nteams; i++) {
        if (i == 0 || cmp_row_rank_keys(&st->snapshot[i - 1], &st->snapshot[i]) != 0)
            st->snapshot[i].rank = (uint32_t)(i + 1);
        else
            st->snapshot[i].rank = st->snapshot[i - 1].rank;
    }

    return st->snapshot;
}
