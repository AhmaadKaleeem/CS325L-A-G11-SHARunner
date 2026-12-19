"""Seeded EXP-01 job lists. The driver, the verifier and the tests all use this module.

Each function returns a list of (arrival_ms, demand_cpu_ms) pairs. Job numbers
follow list order. All values are whole milliseconds.
"""

import random

KINDS = ('burst', 'spread', 'mixed')
BURST_DEMAND_MS = (25, 130)
SHORT_DEMAND_MS = (5, 30)
LONG_DEMAND_MS = (400, 800)
LONG_FRACTION = 0.1
SPREAD_LOAD = 0.9


def long_job_count(jobs):
    return max(1, round(jobs * LONG_FRACTION))


def generate(kind, jobs, seed):
    rng = random.Random(seed)
    if kind == 'burst':
        return [(0, rng.randint(*BURST_DEMAND_MS)) for _ in range(jobs)]
    if kind == 'spread':
        demands = [rng.randint(*BURST_DEMAND_MS) for _ in range(jobs)]
        window = round(SPREAD_LOAD * sum(demands) / 2)
        arrivals = sorted(rng.randint(0, window) for _ in range(jobs))
        return list(zip(arrivals, demands))
    if kind == 'mixed':
        longs = long_job_count(jobs)
        demands = [rng.randint(*LONG_DEMAND_MS) for _ in range(longs)]
        demands += [rng.randint(*SHORT_DEMAND_MS) for _ in range(jobs - longs)]
        rng.shuffle(demands)
        return [(0, demand) for demand in demands]
    raise ValueError(f'unknown workload kind {kind!r}')
