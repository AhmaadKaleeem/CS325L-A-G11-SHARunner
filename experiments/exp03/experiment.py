"""EXP-03 driver: Priority with Aging vs SJF on steady and burst workloads."""

import argparse
import csv
import json
import math
import os
import platform
import sys
from pathlib import Path

from workloads import JOB_COUNTS, KINDS, SEEDS, generate

POLICIES = ("sjf", "priority_aging_500", "priority_aging_2000")


def simulate(jobs, policy, slots=2):
    remaining = [dict(j) for j in jobs]
    remaining.sort(key=lambda j: (j["arrival_ms"], j["job_id"]))

    slot_free = [0] * slots
    ready = []
    idx = 0
    n = len(remaining)
    records = []

    def pick_next(now):
        if policy == "sjf":
            best = min(range(len(ready)),
                       key=lambda i: (ready[i]["est_len_ms"], ready[i]["arrival_ms"], ready[i]["job_id"]))
            return ready.pop(best)
        if policy.startswith("priority_aging_"):
            step = int(policy.rsplit("_", 1)[1])
            best = min(
                range(len(ready)),
                key=lambda i: (
                    -(ready[i]["base_priority"] + (now - ready[i]["arrival_ms"]) // step),
                    ready[i]["arrival_ms"],
                    ready[i]["job_id"],
                ),
            )
            return ready.pop(best)
        raise ValueError(f"unknown policy {policy!r}")

    while idx < n or ready:
        # Earliest slot free time.
        next_slot_idx = min(range(slots), key=lambda s: slot_free[s])
        now = slot_free[next_slot_idx]

        while idx < n and remaining[idx]["arrival_ms"] <= now:
            ready.append(remaining[idx])
            idx += 1

        if not ready:
            # Advance time to the next arrival.
            now = remaining[idx]["arrival_ms"]
            for s in range(slots):
                if slot_free[s] < now:
                    slot_free[s] = now
            while idx < n and remaining[idx]["arrival_ms"] <= now:
                ready.append(remaining[idx])
                idx += 1
            next_slot_idx = min(range(slots), key=lambda s: slot_free[s])

        job = pick_next(now)
        start_ms = now
        finish_ms = start_ms + job["est_len_ms"]
        wait_ms = start_ms - job["arrival_ms"]
        slot_free[next_slot_idx] = finish_ms

        records.append({
            "job_id": job["job_id"],
            "arrival_ms": job["arrival_ms"],
            "test_count": job["test_count"],
            "tl_ms": job["tl_ms"],
            "est_len_ms": job["est_len_ms"],
            "base_priority": job["base_priority"],
            "start_ms": start_ms,
            "finish_ms": finish_ms,
            "wait_ms": wait_ms,
        })

    return records


def mean_sd(vals):
    m = sum(vals) / len(vals)
    if len(vals) < 2:
        return m, 0.0
    var = sum((v - m) ** 2 for v in vals) / (len(vals) - 1)
    return m, math.sqrt(var)


def run_all(out_dir: Path, slots: int = 2):
    out_dir.mkdir(parents=True, exist_ok=True)
    jobs_rows = []
    trial_rows = []

    for kind in KINDS:
        for count in JOB_COUNTS:
            for seed in SEEDS:
                wl = generate(kind, count, seed)
                for policy in POLICIES:
                    recs = simulate(wl, policy, slots=slots)
                    waits = [r["wait_ms"] for r in recs]
                    mean_w = sum(waits) / len(waits)
                    max_w = max(waits)
                    makespan = max(r["finish_ms"] for r in recs)
                    trial_rows.append({
                        "workload": kind,
                        "job_count": count,
                        "seed": seed,
                        "policy": policy,
                        "mean_wait_ms": f"{mean_w:.3f}",
                        "max_wait_ms": max_w,
                        "makespan_ms": makespan,
                    })
                    for r in recs:
                        jobs_rows.append({
                            "workload": kind,
                            "job_count": count,
                            "seed": seed,
                            "policy": policy,
                            **r,
                        })

    with open(out_dir / "jobs.csv", "w", newline="") as f:
        w = csv.DictWriter(f, fieldnames=list(jobs_rows[0].keys()))
        w.writeheader()
        w.writerows(jobs_rows)

    with open(out_dir / "trial_metrics.csv", "w", newline="") as f:
        w = csv.DictWriter(f, fieldnames=list(trial_rows[0].keys()))
        w.writeheader()
        w.writerows(trial_rows)

    summary_rows = []
    for kind in KINDS:
        for count in JOB_COUNTS:
            for policy in POLICIES:
                sub = [t for t in trial_rows
                       if t["workload"] == kind and t["job_count"] == count and t["policy"] == policy]
                mw, sd_mw = mean_sd([float(t["mean_wait_ms"]) for t in sub])
                xw, sd_xw = mean_sd([float(t["max_wait_ms"]) for t in sub])
                summary_rows.append({
                    "workload": kind,
                    "job_count": count,
                    "policy": policy,
                    "mean_wait_ms": f"{mw:.3f}",
                    "sd_wait_ms": f"{sd_mw:.3f}",
                    "max_wait_ms": f"{xw:.3f}",
                    "sd_max_wait_ms": f"{sd_xw:.3f}",
                })

    with open(out_dir / "summary.csv", "w", newline="") as f:
        w = csv.DictWriter(f, fieldnames=list(summary_rows[0].keys()))
        w.writeheader()
        w.writerows(summary_rows)

    env = {
        "python": sys.version,
        "platform": platform.platform(),
        "slots": slots,
        "seeds": list(SEEDS),
        "job_counts": list(JOB_COUNTS),
        "workloads": list(KINDS),
        "policies": list(POLICIES),
    }
    (out_dir / "environment.json").write_text(json.dumps(env, indent=2) + "\n")


def main():
    p = argparse.ArgumentParser()
    p.add_argument("--output", default="experiments/exp03/results/wsl-run")
    p.add_argument("--slots", type=int, default=2)
    args = p.parse_args()
    run_all(Path(args.output), slots=args.slots)


if __name__ == "__main__":
    main()
