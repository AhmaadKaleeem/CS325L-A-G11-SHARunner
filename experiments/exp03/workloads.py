"""Seeded EXP-03 job lists for Contest scheduling (SJF vs Priority with Aging).

Each job is a dict: job_id, arrival_ms, test_count, tl_ms, est_len_ms, base_priority.
"""

import random

KINDS = ("steady", "burst")
SEEDS = (11, 29, 47)
JOB_COUNTS = (20, 50, 100, 200)


def generate(kind, jobs, seed):
    rng = random.Random(seed)
    items = []
    for idx in range(jobs):
        is_long = rng.random() < 0.2
        if is_long:
            tests = rng.randint(6, 10)
            tl_ms = rng.choice((1000, 1500, 2000))
        else:
            tests = rng.randint(1, 3)
            tl_ms = rng.choice((200, 300, 500))
        est_len_ms = tests * tl_ms
        base_priority = rng.randint(1, 5)
        items.append((idx, tests, tl_ms, est_len_ms, base_priority))

    total_work = sum(x[3] for x in items)
    if kind == "steady":
        # Spread arrivals across ~95% of single-slot capacity.
        window = max(1000, round(0.48 * total_work))
        arrivals = sorted(rng.randint(0, window) for _ in range(jobs))
    elif kind == "burst":
        # End-of-contest burst: all jobs arrive within 500 ms.
        arrivals = sorted(rng.randint(0, 500) for _ in range(jobs))
    else:
        raise ValueError(f"unknown workload kind {kind!r}")

    out = []
    for (idx, tests, tl_ms, est_len_ms, prio), arr in zip(items, arrivals):
        out.append({
            "job_id": idx,
            "arrival_ms": arr,
            "test_count": tests,
            "tl_ms": tl_ms,
            "est_len_ms": est_len_ms,
            "base_priority": prio,
        })
    return out
