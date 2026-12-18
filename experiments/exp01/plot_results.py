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
METRICS = ("mean_wait_ms", "mean_turnaround_ms", "mean_first_dispatch_ms")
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
            jobs = int(row["jobs"])
            seed = int(row["seed"])
            policy = (row["policy"], row["quantum_ms"])
            key = (jobs, seed, policy)
            if key in trials or policy not in POLICIES:
                raise ValueError(f"duplicate trial or unknown policy: {key}")
            if jobs < 2 or int(row["peak_slots"]) != 2 or int(row["slices"]) < jobs:
                raise ValueError(f"invalid slot or slice count: {key}")
            metrics = {name: float(row[name]) for name in METRICS}
            if not all(math.isfinite(value) and value >= 0 for value in metrics.values()):
                raise ValueError(f"invalid timing measurement: {key}")
            first, wait, turnaround = (metrics[METRICS[i]] for i in (2, 0, 1))
            if first > wait or wait > turnaround:
                raise ValueError(f"inconsistent waiting or turnaround: {key}")
            trials[key] = metrics

    sizes = sorted({jobs for jobs, _, _ in trials})
    seeds = sorted({seed for _, seed, _ in trials})
    if not sizes or len(seeds) < 2:
        raise ValueError("need at least one workload size and two paired seeds")
    missing = {(jobs, seed, policy) for jobs in sizes for seed in seeds for policy in POLICIES}
    missing.difference_update(trials)
    if missing:
        raise ValueError(f"unpaired trials, missing {sorted(missing)}")
    return sizes, seeds, trials


def summarize(sizes, seeds, trials):
    summary = {}
    for jobs in sizes:
        for policy in POLICIES:
            stats = {}
            for metric in METRICS:
                values = [trials[jobs, seed, policy][metric] for seed in seeds]
                stats[metric] = mean(values)
                stats[metric.replace("mean_", "sd_", 1)] = stdev(values)
            summary[jobs, policy] = stats
    return summary


def write_summary(path, seeds, summary):
    columns = [name for metric in METRICS for name in (metric, metric.replace("mean_", "sd_", 1))]
    with path.open("w", newline="", encoding="utf-8") as stream:
        writer = csv.DictWriter(stream, fieldnames=["jobs", "policy", "quantum_ms", "trials", *columns])
        writer.writeheader()
        for (jobs, (policy, quantum)), stats in summary.items():
            writer.writerow({"jobs": jobs, "policy": policy, "quantum_ms": quantum, "trials": len(seeds), **stats})


def render(directory, sizes, seeds, trials, summary):
    with plt.rc_context({"font.family": "DejaVu Sans", "font.size": 10, "pdf.fonttype": 42}):
        fig, axes = plt.subplots(1, 2, figsize=(10.6, 4.4))
        fig.subplots_adjust(left=0.09, right=0.98, bottom=0.19, top=0.77, wspace=0.26)
        fig.suptitle("FCFS vs Round Robin across two Runner slots", y=0.965, fontsize=15, fontweight="bold")
        panels = ("Mean waiting time (ms)", "Mean turnaround time (ms)")
        for axis, metric, label in zip(axes, METRICS, panels):
            for policy, (name, color, marker, linestyle) in zip(POLICIES, STYLES):
                axis.scatter(
                    [jobs for jobs in sizes for _ in seeds],
                    [trials[jobs, seed, policy][metric] for jobs in sizes for seed in seeds],
                    marker=marker, color=color, alpha=0.35, s=12, linewidths=0,
                )
                axis.errorbar(
                    sizes, [summary[jobs, policy][metric] for jobs in sizes],
                    yerr=[summary[jobs, policy][metric.replace("mean_", "sd_", 1)] for jobs in sizes],
                    label=name, color=color, linestyle=linestyle, marker=marker,
                    linewidth=1.5, markersize=4.5, elinewidth=1, capsize=2,
                )
            axis.set(xlabel="Jobs queued", ylabel=label, ylim=(0, None), xticks=sizes)
            axis.spines[["top", "right"]].set_visible(False)
            axis.grid(axis="y", color="#dce2e6", linewidth=0.6)
            axis.set_axisbelow(True)
        handles, labels = axes[0].get_legend_handles_labels()
        fig.legend(handles, labels, loc="upper center", bbox_to_anchor=(0.5, 0.88), ncols=4, frameon=False)
        fig.supxlabel(f"Faint points show {len(seeds)} seeded trials per condition. Whiskers show mean ± sample SD.",
                     fontsize=9, color="#3d464d", y=0.04)
        fig.savefig(directory / "scheduling.png", dpi=220, facecolor="white")
        fig.savefig(directory / "scheduling.pdf", facecolor="white")
        plt.close(fig)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("result_directory", type=Path)
    directory = parser.parse_args().result_directory
    sizes, seeds, trials = read_trials(directory / "trial_metrics.csv")
    summary = summarize(sizes, seeds, trials)
    write_summary(directory / "summary.csv", seeds, summary)
    render(directory, sizes, seeds, trials, summary)


if __name__ == "__main__":
    main()
