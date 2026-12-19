#include "score.h"

#undef NDEBUG /* these tests are the checks; keep assert active in Release */
#include <assert.h>
#include <stdio.h>
#include <string.h>

static void apply_ok(score_state *st, const char *id, const char *prob,
                     const char *team, const char *verdict, uint64_t ms,
                     int want_applied)
{
    int applied = -1;
    int rc = score_apply(st, id, prob, team, verdict, ms, &applied);
    assert(rc == 0);
    assert(applied == want_applied);
}

static void test_ac_first_try(void)
{
    score_state *st = score_create();
    assert(st != NULL);

    apply_ok(st, "0001", "A", "alpha", "AC", 600000ULL, 1); /* 10 min */

    size_t n = 0;
    const score_row *rows = score_standings(st, &n);
    assert(n == 1);
    assert(rows[0].rank == 1);
    assert(strcmp(rows[0].team, "alpha") == 0);
    assert(rows[0].solved == 1);
    assert(rows[0].penalty_min == 10);
    assert(rows[0].last_ac_ms == 600000ULL);
    score_destroy(st);
}

static void test_wa_then_ac_and_ac_then_wa_ignored(void)
{
    score_state *st = score_create();
    /* 2 eligible wrong attempts + 1 CE (not penalized) + AC at 30 min */
    apply_ok(st, "01", "A", "alpha", "WA", 60000ULL, 1);
    apply_ok(st, "02", "A", "alpha", "CE", 120000ULL, 1);
    apply_ok(st, "03", "A", "alpha", "TLE", 180000ULL, 1);
    apply_ok(st, "04", "A", "alpha", "AC", 1800000ULL, 1); /* 30 + 2*20 = 70 */
    /* Subsequent WA and AC on same solved problem must be ignored. */
    apply_ok(st, "05", "A", "alpha", "WA", 2400000ULL, 1);
    apply_ok(st, "06", "A", "alpha", "AC", 3000000ULL, 1);

    size_t n = 0;
    const score_row *rows = score_standings(st, &n);
    assert(n == 1);
    assert(rows[0].solved == 1);
    assert(rows[0].penalty_min == 70);
    assert(rows[0].last_ac_ms == 1800000ULL);
    assert(rows[0].nprobs == 1);
    assert(rows[0].probs[0].solved == 1);
    assert(rows[0].probs[0].wrong_attempts == 2);
    score_destroy(st);
}

static void test_unsolved_penalty_not_counted(void)
{
    score_state *st = score_create();
    apply_ok(st, "01", "A", "alpha", "AC", 600000ULL, 1);  /* 10 min */
    apply_ok(st, "02", "B", "alpha", "WA", 900000ULL, 1);
    apply_ok(st, "03", "B", "alpha", "MLE", 1200000ULL, 1);
    apply_ok(st, "04", "B", "alpha", "RE", 1500000ULL, 1);

    size_t n = 0;
    const score_row *rows = score_standings(st, &n);
    assert(n == 1);
    assert(rows[0].solved == 1);
    assert(rows[0].penalty_min == 10);
    score_destroy(st);
}

static void test_ie_and_ce_not_penalized(void)
{
    score_state *st = score_create();
    apply_ok(st, "01", "A", "alpha", "IE", 60000ULL, 1);
    apply_ok(st, "02", "A", "alpha", "CE", 120000ULL, 1);
    apply_ok(st, "03", "A", "alpha", "AC", 300000ULL, 1); /* 5 min, 0 wrong */

    size_t n = 0;
    const score_row *rows = score_standings(st, &n);
    assert(n == 1);
    assert(rows[0].penalty_min == 5);
    assert(rows[0].probs[0].wrong_attempts == 0);
    score_destroy(st);
}

static void test_tie_break_and_ranks(void)
{
    score_state *st = score_create();
    /* team_c: 2 solved, 50 min, last AC 1500000 */
    apply_ok(st, "01", "A", "team_c", "AC", 600000ULL, 1);
    apply_ok(st, "02", "B", "team_c", "WA", 900000ULL, 1);
    apply_ok(st, "03", "B", "team_c", "AC", 1200000ULL, 1); /* 10 + 20 + 20 = 50 */

    /* team_b: 2 solved, 50 min, last AC 1800000 (loses on last_ac_ms) */
    apply_ok(st, "04", "A", "team_b", "WA", 300000ULL, 1);
    apply_ok(st, "05", "A", "team_b", "AC", 600000ULL, 1);  /* 10 + 20 = 30 */
    apply_ok(st, "06", "B", "team_b", "AC", 1200000ULL, 1); /* 20 -> total 50, last 1200000 */
    /* Wait: both have last_ac_ms 1200000! Let's make team_b last AC 1500000 and A 300000 */
    /* Actually team_b: 300000 (5m)+20=25, + 1500000 (25m) = 50. */

    /* Let's use team_a: 2 solved, 40 min */
    apply_ok(st, "07", "A", "team_a", "AC", 1200000ULL, 1);
    apply_ok(st, "08", "B", "team_a", "AC", 1200000ULL, 1);

    /* team_d: 1 solved, 5 min */
    apply_ok(st, "09", "A", "team_d", "AC", 300000ULL, 1);

    /* team_e: 2 solved, 50 min, last AC 1200000 (exact tie with team_b and team_c) */
    apply_ok(st, "10", "A", "team_e", "WA", 100000ULL, 1);
    apply_ok(st, "11", "A", "team_e", "AC", 600000ULL, 1);
    apply_ok(st, "12", "B", "team_e", "AC", 1200000ULL, 1);

    size_t n = 0;
    const score_row *rows = score_standings(st, &n);
    assert(n == 5);
    assert(strcmp(rows[0].team, "team_a") == 0 && rows[0].rank == 1);
    assert(strcmp(rows[1].team, "team_b") == 0 && rows[1].rank == 2);
    assert(strcmp(rows[2].team, "team_c") == 0 && rows[2].rank == 2);
    assert(strcmp(rows[3].team, "team_e") == 0 && rows[3].rank == 2);
    assert(strcmp(rows[4].team, "team_d") == 0 && rows[4].rank == 5);
    score_destroy(st);
}

static void test_duplicate_event_ignored_and_replay_equals_live(void)
{
    score_state *live = score_create();
    score_state *replay = score_create();

    struct {
        const char *id;
        const char *prob;
        const char *team;
        const char *verdict;
        uint64_t ms;
    } events[] = {
        {"id1", "p1", "t1", "WA", 10000},
        {"id2", "p1", "t2", "AC", 120000},
        {"id3", "p1", "t1", "AC", 240000},
        {"id4", "p2", "t2", "TLE", 300000},
        {"id5", "p2", "t2", "AC", 360000},
    };

    for (size_t i = 0; i < sizeof(events) / sizeof(events[0]); i++) {
        apply_ok(live, events[i].id, events[i].prob, events[i].team,
                 events[i].verdict, events[i].ms, 1);
        /* Duplicate event must be ignored. */
        apply_ok(live, events[i].id, events[i].prob, events[i].team,
                 events[i].verdict, events[i].ms, 0);
    }

    for (size_t i = 0; i < sizeof(events) / sizeof(events[0]); i++) {
        apply_ok(replay, events[i].id, events[i].prob, events[i].team,
                 events[i].verdict, events[i].ms, 1);
    }

    size_t n1 = 0, n2 = 0;
    const score_row *r1 = score_standings(live, &n1);
    const score_row *r2 = score_standings(replay, &n2);
    assert(n1 == n2);
    for (size_t i = 0; i < n1; i++) {
        assert(r1[i].rank == r2[i].rank);
        assert(strcmp(r1[i].team, r2[i].team) == 0);
        assert(r1[i].solved == r2[i].solved);
        assert(r1[i].penalty_min == r2[i].penalty_min);
        assert(r1[i].last_ac_ms == r2[i].last_ac_ms);
    }

    score_destroy(live);
    score_destroy(replay);
}

static void test_invalid_inputs(void)
{
    score_state *st = score_create();
    int applied = 0;
    assert(score_apply(st, "", "A", "t1", "AC", 0, &applied) == -1);
    assert(score_apply(st, "id1", "A", "t1", "BAD", 0, &applied) == -1);
    assert(score_apply(st, "id1", "", "t1", "AC", 0, &applied) == -1);
    assert(score_apply(st, "id1", "A", "", "AC", 0, &applied) == -1);
    score_destroy(st);
}

int main(void)
{
    test_ac_first_try();
    test_wa_then_ac_and_ac_then_wa_ignored();
    test_unsolved_penalty_not_counted();
    test_ie_and_ce_not_penalized();
    test_tie_break_and_ranks();
    test_duplicate_event_ignored_and_replay_equals_live();
    test_invalid_inputs();
    printf("test_score: all tests passed\n");
    return 0;
}
