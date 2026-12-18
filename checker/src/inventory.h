/* The frozen test inventory: problems published under <root>/tests at startup. */
#ifndef CHECKER_INVENTORY_H
#define CHECKER_INVENTORY_H

#include "engine.h"

#define SHARUNNER_ROOT "/tmp/sharunner"

typedef struct inventory inventory;

/* Copies every problem in `dir` to <root>/tests; NULL (with a message on stderr) if any is invalid. */
inventory *inventory_publish(const char *dir);
/* engine_lookup_fn: the problem named in <root>/stage/<id>/manifest. */
int inventory_lookup(void *inv, const char *id, engine_problem *out);

#endif
