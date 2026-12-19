#include <stdlib.h>
#include "cache.h"

typedef struct {
    int used, key;
    unsigned long stamp; /* FIFO: when loaded; LRU: when last used */
    char *data;
    size_t len;
} slot;

struct cache {
    cache_policy policy;
    unsigned slots;
    cache_load_fn load;
    void *ctx;
    unsigned long clock, hits, misses;
    slot slot[];
};

cache *cache_new(cache_policy policy, unsigned slots, cache_load_fn load, void *ctx) {
    cache *c = slots ? calloc(1, sizeof *c + slots * sizeof(slot)) : 0;
    if (!c) return 0;
    c->policy = policy;
    c->slots = slots;
    c->load = load;
    c->ctx = ctx;
    return c;
}

void cache_free(cache *c) {
    unsigned i;
    if (!c) return;
    for (i = 0; i < c->slots; i++) free(c->slot[i].data);
    free(c);
}

/* Linear search: the experiment has at most 32 slots. */
const char *cache_get(cache *c, int key, size_t *len) {
    slot *victim = c->slot;
    char *data;
    size_t n;
    unsigned i;
    for (i = 0; i < c->slots; i++) {
        slot *s = &c->slot[i];
        if (s->used && s->key == key) {
            c->hits++;
            if (c->policy == CACHE_LRU) s->stamp = ++c->clock;
            *len = s->len;
            return s->data;
        }
        if (s->stamp < victim->stamp) victim = s; /* empty slots have stamp 0: used first */
    }
    if (c->load(c->ctx, key, &data, &n) != 0) return 0;
    c->misses++;
    free(victim->data);
    victim->used = 1;
    victim->key = key;
    victim->data = data;
    victim->len = *len = n;
    victim->stamp = ++c->clock;
    return data;
}

unsigned long cache_hits(const cache *c) { return c->hits; }
unsigned long cache_misses(const cache *c) { return c->misses; }
