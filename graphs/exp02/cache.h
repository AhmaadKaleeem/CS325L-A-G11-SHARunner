/* k-slot cache of expected-output files with FIFO or LRU replacement (G11-H-M6). */
#ifndef CHECKER_CACHE_H
#define CHECKER_CACHE_H

#include <stddef.h>

typedef enum { CACHE_FIFO, CACHE_LRU } cache_policy;

/* Loads the file for `key` into a malloc'd buffer the cache then owns; 0 on success. */
typedef int (*cache_load_fn)(void *ctx, int key, char **data, size_t *len);

typedef struct cache cache;

/* NULL if slots is 0 or memory runs out. */
cache *cache_new(cache_policy policy, unsigned slots, cache_load_fn load, void *ctx);
void cache_free(cache *c);

/* The bytes for `key`, valid until the next cache_get; NULL if it cannot be loaded. */
const char *cache_get(cache *c, int key, size_t *len);

unsigned long cache_hits(const cache *c);
unsigned long cache_misses(const cache *c); /* the experiment's "page faults" */

#endif
