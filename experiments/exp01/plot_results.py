#!/usr/bin/env python3
"""Validate and plot paired EXP-01 trial measurements."""

import argparse
import csv
import math
from pathlib import Path
from statistics import mean, stdev

import matplotlib

matplotlib.use("Agg")
from matplotlib import pyplot as plt


POLICIES = (("FCFS", ""), ("RR", "10"), ("RR", "50"), ("RR", "100"))
# Summary base name -> column in trial_metrics.csv, plot axis label.
METRICS = {
    "wait_ms": ("mean_wait_ms", "Mean waiting time (ms)"),
    "turnaround_ms": ("mean_turnaround_ms", "Mean turnaround time (ms)"),
    "first_dispatch_ms": ("mean_first_dispatch_ms", "Mean first dispatch (ms)"),
    "makespan_ms": ("makespan_ms", "Makespan (ms)"),
    "throughput_jobs_per_s": ("throughput_jobs_per_s", "Throughput (jobs/s)"),
}
PLOTTED = ("wait_ms", "turnaround_ms", "first_dispatch_ms", "throughput_jobs_per_s")
WORKLOAD_TITLES = {
    "burst": "Burst: all jobs at 0 ms, 25-130 ms each",
    "spread": "Spread: arrivals over a window, 25-130 ms each",
    "mixed": "Mixed: short 5-30 ms jobs and 10% long 400-800 ms jobs",
}
STYLES = (
    ("FCFS", "#333333", "o", "-"),
    ("RR · 10 ms", "#0072B2", "s", "--"),
    ("RR · 50 ms", "#D55E00", "^", "-."),
    ("RR · 100 ms", "#007F63", "D", ":"),
)


def read_trials(path):
    trials = {}
    with path.open(newline="", encoding="utf-8-sig") as stream:
        for row in csv.DictReader(stream):
            workload = row["workload"]
            jobs, seed, repeat = int(row["jobs"]), int(row["seed"]), int(row["repeat"])
            policy = (row["policy"], row["quantum_ms"])
            key = (workload, jobs, seed, repeat, policy)
            if key in trials or policy not in POLICIES:
                raise ValueError(f"duplicate trial or unknown policy: {key}")
            if jobs < 2 or int(row["peak_slots"]) != 2 or int(row["slices"]) < jobs:
                raise ValueError(f"invalid slot or slice count: {key}")
            metrics = {base: float(row[column]) for base, (column, _) in METRICS.items()}
            if not all(math.isfinite(value) and value >= 0 for value in metrics.values()):
                raise ValueError(f"invalid timing measurement: {key}")
            if (metrics["first_dispatch_ms"] > metrics["wait_ms"] + 1e-6
                    or metrics["wait_ms"] > metrics["turnaround_ms"] + 1e-6):
                raise ValueError(f"inconsistent waiting or turnaround: {key}")
            trials[key] = metrics

    workloads = [name for name in WORKLOAD_TITLES if any(key[0] == name for key in trials)]
    sizes = sorted({key[1] for key in trials})
    seeds = sorted({key[2] for key in trials})
    repeats = sorted({key[3] for key in trials})
    if not workloads or not sizes or len(seeds) < 2:
        raise ValueError("need a known workload, one job count and two paired seeds")
    missing = {(w, jobs, seed, repeat, policy) for w in workloads for jobs in sizes
               for seed in seeds for repeat in repeats for policy in POLICIES}
    missing.difference_update(trials)
    if missing or len(trials) != len(workloads) * len(sizes) * len(seeds) * len(repeats) * len(POLICIES):
        raise ValueError(f"unpaired or extra trials, missing {sorted(missing)[:5]}")
    return workloads, sizes, seeds, repeats, trials


def sd(values):
    return stdev(values) if len(values) > 1 else None


def summarize(workloads, sizes, seeds, repeats, trials):
    """Mean over seeds and repeats, SD across per-seed means, and mean per-seed SD across repeats."""
    summary = {}
    for workload in workloads:
        for jobs in sizes:
            for policy in POLICIES:
                stats = {}
                for base in METRICS:
                    per_seed = [[trials[workload, jobs, seed, repeat, policy][base] for repeat in repeats]
                                for seed in seeds]
                    seed_means = [mean(values) for values in per_seed]
                    repeat_sds = [sd(values) for values in per_seed]
                    stats[f"mean_{base}"] = mean(seed_means)
                    stats[f"sd_seed_{base}"] = sd(seed_means)
                    stats[f"sd_repeat_{base}"] = None if None in repeat_sds else mean(repeat_sds)
                summary[workload, jobs, policy] = stats
    return summary


def write_summary(path, seeds, repeats, summary):
    columns = [f"{kind}_{base}" for base in METRICS for kind in ("mean", "sd_seed", "sd_repeat")]
    with path.open("w", newline="", encoding="utf-8") as stream:
        writer = csv.DictWriter(stream, fieldnames=["workload", "jobs", "policy", "quantum_ms",
                                                    "seeds", "repeats", "trials", *columns])
        writer.writeheader()
        for (workload, jobs, (policy, quantum)), stats in summary.items():
            writer.writerow({"workload": workload, "jobs": jobs, "policy": policy, "quantum_ms": quantum,
                             "seeds": len(seeds), "repeats": len(repeats), "trials": len(seeds) * len(repeats),
                             **{name: ("" if value is None else value) for name, value in stats.items()}})


def render(directory, workloads, sizes, seeds, repeats, trials, summary):
    with plt.rc_context({"font.family": "DejaVu Sans", "font.size": 9, "pdf.fonttype": 42}):
        fig, axes = plt.subplots(len(workloads), len(PLOTTED), figsize=(15, 3.6 * len(workloads) + 1.4),
                                 squeeze=False)
        fig.subplots_adjust(left=0.06, right=0.99, bottom=0.08, top=0.88, wspace=0.28, hspace=0.62)
        fig.suptitle("FCFS vs Round Robin across two Runner slots", y=0.985, fontsize=15, fontweight="bold")
        for row, workload in enumerate(workloads):
            for axis, base in zip(axes[row], PLOTTED):
                for policy, (name, color, marker, linestyle) in zip(POLICIES, STYLES):
                    axis.scatter(
                        [jobs for jobs in sizes for _ in seeds for _ in repeats],
                        [trials[workload, jobs, seed, repeat, policy][base]
                         for jobs in sizes for seed in seeds for repeat in repeats],
                        marker=marker, color=color, alpha=0.25, s=8, linewidths=0,
                    )
                    axis.errorbar(
                        sizes, [summary[workload, jobs, policy][f"mean_{base}"] for jobs in sizes],
                        yerr=[summary[workload, jobs, policy][f"sd_seed_{base}"] for jobs in sizes],
                        label=name, color=color, linestyle=linestyle, marker=marker,
                        linewidth=1.4, markersize=4, elinewidth=1, capsize=2,
                    )
                axis.set(xlabel="Jobs queued", ylabel=METRICS[base][1], ylim=(0, None), xticks=sizes)
                axis.spines[["top", "right"]].set_visible(False)
                axis.grid(axis="y", color="#dce2e6", linewidth=0.6)
                axis.set_axisbelow(True)
            axes[row][0].annotate(WORKLOAD_TITLES[workload], xy=(0, 1.16), xycoords="axes fraction",
                                  fontsize=11, fontweight="bold")
        handles, labels = axes[0][0].get_legend_handles_labels()
        fig.legend(handles, labels, loc="upper center", bbox_to_anchor=(0.5, 0.955), ncols=4, frameon=False)
        fig.supxlabel(f"Faint points: {len(seeds) * len(repeats)} trials per condition "
                      f"({len(seeds)} seeds x {len(repeats)} repeats). Lines: mean. Whiskers: sample SD across seed means.",
                      fontsize=9, color="#3d464d", y=0.01)
        fig.savefig(directory / "scheduling.png", dpi=170, facecolor="white")
        fig.savefig(directory / "scheduling.pdf", facecolor="white")
        plt.close(fig)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("result_directory", type=Path)
    directory = parser.parse_args().result_directory
    workloads, sizes, seeds, repeats, trials = read_trials(directory / "trial_metrics.csv")
    summary = summarize(workloads, sizes, seeds, repeats, trials)
    write_summary(directory / "summary.csv", seeds, repeats, summary)
    render(directory, workloads, sizes, seeds, repeats, trials, summary)


if __name__ == "__main__":
    main()
