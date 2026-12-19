/* EXP-02: FIFO vs LRU on a test-data cache. Writes CSV to stdout; same output on every run.
 *
 * A trace is the order in which expected-output files are needed. Both policies replay the same
 * trace for each seed, so their difference is paired. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include "cache.h"

enum { PROBLEMS = 8, TESTS = 6, FILES = PROBLEMS * TESTS, ACCESSES = 12000, SEEDS = 10 };
enum { FULL, FAILFAST, POPULAR, RANDOM, PATTERNS };
static const char *const NAMES[PATTERNS] = {"full", "failfast", "popular", "random"};

/* splitmix64: defined here so traces do not depend on the C library. */
static uint64_t state;
static uint64_t next(void) {
    uint64_t z = (state += 0x9e3779b97f4a7c15u);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9u;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebu;
    return z ^ (z >> 31);
}
static double uniform(void) { return (double)(next() >> 11) / 9007199254740992.0; }

/* Zipf with s = 1 over the problems: problem i has weight 1/(i+1). */
static int zipf(void) {
    double total = 0, pick;
    int i;
    for (i = 0; i < PROBLEMS; i++) total += 1.0 / (i + 1);
    pick = uniform() * total;
    for (i = 0; i < PROBLEMS - 1 && (pick -= 1.0 / (i + 1)) >= 0; i++) {}
    return i;
}

static void make_trace(int pattern, unsigned seed, int *trace) {
    int n = 0;
    state = seed;
    while (n < ACCESSES) {
        int problem, test;
        if (pattern == RANDOM) { /* control: no locality at all */
            trace[n++] = (int)(next() % FILES);
            continue;
        }
        problem = pattern == POPULAR ? zipf() : (int)(next() % PROBLEMS);
        /* one submission: tests in order; all of them, or until one fails (p = 0.3) */
        for (test = 0; test < TESTS && n < ACCESSES; test++) {
            trace[n++] = problem * TESTS + test;
            if (pattern != FULL && uniform() < 0.3) break;
        }
    }
}

static char dir[] = "/tmp/exp02-XXXXXX";

static int load(void *ctx, int key, char **data, size_t *len) {
    char path[64];
    FILE *f;
    (void)ctx;
    snprintf(path, sizeof path, "%s/%d.out", dir, key);
    if (!(f = fopen(path, "rb"))) return -1;
    if ((*data = malloc(64))) *len = fread(*data, 1, 64, f);
    fclose(f);
    return *data ? 0 : -1;
}

static int make_files(void) {
    int key;
    if (!mkdtemp(dir)) return -1;
    for (key = 0; key < FILES; key++) {
        char path[64];
        FILE *f;
        snprintf(path, sizeof path, "%s/%d.out", dir, key);
        if (!(f = fopen(path, "wb"))) return -1;
        fprintf(f, "expected output of problem %d test %d\n", key / TESTS + 1, key % TESTS + 1);
        if (fclose(f) != 0) return -1;
    }
    return 0;
}

static void remove_files(void) {
    int key;
    for (key = 0; key < FILES; key++) {
        char path[64];
        snprintf(path, sizeof path, "%s/%d.out", dir, key);
        unlink(path);
    }
    rmdir(dir);
}

static unsigned long replay(cache_policy policy, unsigned slots, const int *trace) {
    cache *c = cache_new(policy, slots, load, 0);
    unsigned long misses;
    size_t len;
    int i;
    for (i = 0; c && i < ACCESSES; i++)
        if (!cache_get(c, trace[i], &len)) break;
    if (!c || i < ACCESSES) {
        fprintf(stderr, "exp02: cache failed\n");
        remove_files();
        exit(1);
    }
    misses = cache_misses(c);
    cache_free(c);
    return misses;
}

int main(void) {
    static int trace[ACCESSES];
    int pattern;
    unsigned slots, seed;

    if (make_files() != 0) {
        fprintf(stderr, "exp02: cannot create test files\n");
        return 1;
    }
    puts("pattern,slots,accesses,fifo_misses,lru_misses,fifo_hit_pct,lru_hit_pct,"
         "lru_minus_fifo_pts,lru_minus_fifo_min,lru_minus_fifo_max");
    for (pattern = 0; pattern < PATTERNS; pattern++)
        for (slots = 2; slots <= 32; slots++) {
            double fifo = 0, lru = 0, low = 0, high = 0;
            for (seed = 1; seed <= SEEDS; seed++) {
                unsigned long f, l;
                double gain;
                make_trace(pattern, seed, trace);
                f = replay(CACHE_FIFO, slots, trace);
                l = replay(CACHE_LRU, slots, trace);
                gain = 100.0 * ((double)f - (double)l) / ACCESSES;
                fifo += f;
                lru += l;
                if (seed == 1 || gain < low) low = gain;
                if (seed == 1 || gain > high) high = gain;
            }
            fifo /= SEEDS;
            lru /= SEEDS;
            printf("%s,%u,%d,%.1f,%.1f,%.2f,%.2f,%.2f,%.2f,%.2f\n", NAMES[pattern], slots,
                   ACCESSES, fifo, lru, 100 * (1 - fifo / ACCESSES), 100 * (1 - lru / ACCESSES),
                   100 * (fifo - lru) / ACCESSES, low, high);
        }
    remove_files();
    return 0;
}
