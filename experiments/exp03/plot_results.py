"""Plot EXP-03 mean and max queue waiting time from summary.csv."""

import csv
import sys
from pathlib import Path


def main():
    res_dir = Path(sys.argv[1])
    try:
        import matplotlib.pyplot as plt
    except ImportError:
        print("matplotlib not installed; skipping plot generation")
        return

    with open(res_dir / "summary.csv", newline="") as f:
        rows = list(csv.DictReader(f))

    fig, axes = plt.subplots(2, 2, figsize=(10, 7), sharex=True)
    workloads = ("steady", "burst")
    policies = ("sjf", "priority_aging_500", "priority_aging_2000")
    labels = {
        "sjf": "SJF",
        "priority_aging_500": "Priority + Aging (500 ms)",
        "priority_aging_2000": "Priority + Aging (2000 ms)",
    }

    for col, wl in enumerate(workloads):
        for pol in policies:
            sub = sorted(
                [r for r in rows if r["workload"] == wl and r["policy"] == pol],
                key=lambda r: int(r["job_count"]),
            )
            xs = [int(r["job_count"]) for r in sub]
            means = [float(r["mean_wait_ms"]) for r in sub]
            maxs = [float(r["max_wait_ms"]) for r in sub]
            axes[0, col].plot(xs, means, marker="o", label=labels[pol])
            axes[1, col].plot(xs, maxs, marker="s", label=labels[pol])

        axes[0, col].set_title(f"{wl} — Mean Wait")
        axes[1, col].set_title(f"{wl} — Max Wait")
        axes[1, col].set_xlabel("Jobs")

    axes[0, 0].set_ylabel("Mean wait (ms)")
    axes[1, 0].set_ylabel("Max wait (ms)")
    axes[0, 0].legend(fontsize=8)
    fig.tight_layout()
    fig.savefig(res_dir / "exp03_waiting.png", dpi=150)
    fig.savefig(res_dir / "exp03_waiting.pdf")
    print(f"Saved plots to {res_dir}")


if __name__ == "__main__":
    main()
