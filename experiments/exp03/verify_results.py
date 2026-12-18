"""Independent verifier for EXP-03 raw traces and summary statistics."""

import csv
import math
import sys
from collections import defaultdict
from pathlib import Path

from experiment import simulate
from workloads import generate


def verify(result_dir: Path, slots: int = 2):
    jobs_path = result_dir / "jobs.csv"
    trials_path = result_dir / "trial_metrics.csv"
    summary_path = result_dir / "summary.csv"

    with open(jobs_path, newline="") as f:
        jobs = list(csv.DictReader(f))
    with open(trials_path, newline="") as f:
        trials = list(csv.DictReader(f))
    with open(summary_path, newline="") as f:
        summary = list(csv.DictReader(f))

    by_trial = defaultdict(list)
    for row in jobs:
        key = (row["workload"], int(row["job_count"]), int(row["seed"]), row["policy"])
        by_trial[key].append(row)

    # Recompute every trial from workloads and verify exact match with jobs.csv and trial_metrics.csv.
    trial_map = {(t["workload"], int(t["job_count"]), int(t["seed"]), t["policy"]): t for t in trials}
    assert set(by_trial.keys()) == set(trial_map.keys()), "trial key mismatch"

    for key, rows in by_trial.items():
        kind, count, seed, policy = key
        wl = generate(kind, count, seed)
        expected = simulate(wl, policy, slots=slots)
        assert len(rows) == len(expected) == count

        rows_sorted = sorted(rows, key=lambda r: int(r["job_id"]))
        exp_sorted = sorted(expected, key=lambda r: r["job_id"])
        for got, exp in zip(rows_sorted, exp_sorted):
            assert int(got["est_len_ms"]) == int(got["test_count"]) * int(got["tl_ms"])
            assert int(got["start_ms"]) == exp["start_ms"]
            assert int(got["finish_ms"]) == exp["finish_ms"]
            assert int(got["wait_ms"]) == exp["wait_ms"]
            assert int(got["wait_ms"]) == int(got["start_ms"]) - int(got["arrival_ms"])
            assert int(got["wait_ms"]) >= 0

        waits = [int(r["wait_ms"]) for r in rows]
        mean_w = sum(waits) / len(waits)
        max_w = max(waits)
        trow = trial_map[key]
        assert abs(float(trow["mean_wait_ms"]) - mean_w) < 0.01
        assert int(trow["max_wait_ms"]) == max_w

    # Recompute summary.csv from trial_metrics.csv.
    for srow in summary:
        sub = [
            t for t in trials
            if t["workload"] == srow["workload"]
            and int(t["job_count"]) == int(srow["job_count"])
            and t["policy"] == srow["policy"]
        ]
        mws = [float(t["mean_wait_ms"]) for t in sub]
        xws = [float(t["max_wait_ms"]) for t in sub]
        mw = sum(mws) / len(mws)
        xw = sum(xws) / len(xws)
        assert abs(float(srow["mean_wait_ms"]) - mw) < 0.01
        assert abs(float(srow["max_wait_ms"]) - xw) < 0.01

    print(f"verify_results: verified {len(trials)} trials and {len(jobs)} job records")


if __name__ == "__main__":
    verify(Path(sys.argv[1]))
