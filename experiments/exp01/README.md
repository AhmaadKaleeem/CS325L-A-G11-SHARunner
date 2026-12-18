# EXP-01 — Two-slot scheduling experiment

**Status:** Live evidence for review. DEC-09 approval and module sign-off remain pending.

## Method

The harness starts the built Runner on a private Linux session. It submits two CPU workers using `SUB` and `RUN` on the real FIFOs. The workers occupy both Runner slots. Each worker pins itself to one of two separate cores. A shared ready queue sends CPU work to the workers over Unix sockets.

- All jobs for a trial arrive at time zero. Each job requires 25–130 ms of CPU time. Each seed and job count uses the same ordered job list for all four policies.
- FCFS sends the full remaining CPU demand. Round Robin sends up to 10, 50 or 100 ms of CPU time, then appends unfinished work to the ready queue. The controller requeues completed slices in observed batch order, using worker finish time and slot number to break ties within a batch.
- The workers perform real CPU work. Round Robin yields at controlled slice boundaries. These trials use synthetic CPU jobs inside the two Runner workers. The production Runner continues to use its existing queue policy.
- Queue wait sums each ready-to-start interval, including wait after requeue. Turnaround runs from arrival to final completion. First dispatch measures arrival to the first slice start. These three metrics use WSL's shared monotonic clock. The slice budget uses each worker's process CPU clock.
- Worker service wall time can include Linux scheduling delay. The comparison includes worker and dispatch overhead. The batch arrivals, synthetic CPU demands, cooperative slices, and host environment limit the scope of the conclusions.

## Reproduce

Run from the repository root as a normal user in WSL Ubuntu:

```sh
cmake -S . -B build-m2
cmake --build build-m2 -j4
python3 experiments/exp01/experiment.py --runner build-m2/sharunner-runner \
    --output build-m2/exp01-replay --cpus 0 2
python3 experiments/exp01/verify_results.py build-m2/exp01-replay
```

Use two available CPUs on separate cores. Choose a new output directory on each run. Render the charts with Python and Matplotlib on either host. The archived graphs use Matplotlib 3.11.1.

```sh
python experiments/exp01/plot_results.py build-m2/exp01-replay
```

## Evidence files

| File | Contents |
|---|---|
| `environment.json` | Kernel, CPU and affinity, seeds, trial order, binary and script digests, and Runner exit status |
| `workload.csv` | Ordered jobs and demand for every shared workload |
| `slices.csv` | Actual worker start and finish clocks, CPU consumed, slot, ready time, and assigned budget |
| `job_metrics.csv` | Waiting, turnaround, first dispatch, and service time per job |
| `trial_metrics.csv` | Mean times, peak overlap, and slice count per trial |
| `summary.csv` | Means and sample standard deviations across the three seeds |
| `scheduling.png` and `scheduling.pdf` | Waiting and turnaround plots. Faint points show individual trials. Whiskers show one sample standard deviation. |

## WSL results

The [archived run](results/wsl-ahmad/environment.json) completed 60 trials, 4,620 job results, and 14,458 measured slices on WSL2. The [independent verifier](verify_results.py) confirmed queue order, CPU budgets, two-slot overlap, and the reported means. Both Runner workers returned `EXIT:0`.

The table shows means across seeds 11, 29, and 47 for the 200-job workloads.

| Policy | Queue wait (ms) | Turnaround (ms) | First dispatch (ms) |
|---|---:|---:|---:|
| FCFS | 3,973 | 4,051 | 3,973 |
| RR 10 ms | 7,044 | 7,136 | 595 |
| RR 50 ms | 5,684 | 5,765 | 2,424 |
| RR 100 ms | 4,877 | 4,957 | 3,795 |

FCFS had the lowest mean wait and turnaround at all five sampled job counts. At 200 jobs, RR 10 ms reduced mean time to first dispatch by 85%. Its mean turnaround increased by 76%. RR 100 ms had the lowest mean wait and turnaround among the three RR settings.

[Charts (PNG)](results/wsl-ahmad/scheduling.png) · [Charts (PDF)](results/wsl-ahmad/scheduling.pdf) · [Summary CSV](results/wsl-ahmad/summary.csv) · [Raw slice trace](results/wsl-ahmad/slices.csv)
