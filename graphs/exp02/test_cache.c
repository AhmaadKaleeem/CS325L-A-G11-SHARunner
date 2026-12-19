/* Expected miss counts are the textbook page-replacement results for this reference string,
 * including Belady's anomaly for FIFO. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cache.h"

static int failures;
#define CHECK(c) ((c) ? (void)0 : (void)(failures++, printf("FAIL line %d: %s\n", __LINE__, #c)))

static int fail_key = -1;
static int load(void *ctx, int key, char **data, size_t *len) {
    (void)ctx;
    if (key == fail_key) return -1;
    if (!(*data = malloc(16))) return -1;
    *len = (size_t)snprintf(*data, 16, "file %d", key);
    return 0;
}

static unsigned long misses(cache_policy policy, unsigned slots) {
    static const int ref[] = {1, 2, 3, 4, 1, 2, 5, 1, 2, 3, 4, 5};
    cache *c = cache_new(policy, slots, load, 0);
    unsigned long n;
    size_t i, len;
    for (i = 0; i < sizeof ref / sizeof *ref; i++) {
        const char *bytes = cache_get(c, ref[i], &len);
        char want[16];
        snprintf(want, sizeof want, "file %d", ref[i]);
        CHECK(bytes && len == strlen(want) && memcmp(bytes, want, len) == 0);
    }
    CHECK(cache_hits(c) + cache_misses(c) == 12);
    n = cache_misses(c);
    cache_free(c);
    return n;
}

int main(void) {
    cache *c;
    size_t len;

    CHECK(misses(CACHE_FIFO, 3) == 9);
    CHECK(misses(CACHE_FIFO, 4) == 10);
    CHECK(misses(CACHE_LRU, 3) == 10);
    CHECK(misses(CACHE_LRU, 4) == 8);
    CHECK(misses(CACHE_FIFO, 5) == 5 && misses(CACHE_LRU, 32) == 5);

    CHECK(cache_new(CACHE_LRU, 0, load, 0) == 0);

    /* a failed load is an error, is not counted, and evicts nothing */
    c = cache_new(CACHE_LRU, 1, load, 0);
    CHECK(cache_get(c, 1, &len) != 0);
    fail_key = 2;
    CHECK(cache_get(c, 2, &len) == 0);
    CHECK(cache_get(c, 1, &len) != 0);
    CHECK(cache_hits(c) == 1 && cache_misses(c) == 1);
    cache_free(c);
    return failures != 0;
}
