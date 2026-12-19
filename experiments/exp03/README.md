# EXP-03 — Priority with Aging versus SJF

**Status:** Simulation evidence for review (G11-S-M6, DEC-09).

## Method

The driver simulates Contest admission into two judge slots on common seeded traces.
Each job has `est_len_ms = test_count * tl_ms` and `base_priority` in 1–5.

- **SJF:** Picks the ready job with the smallest `est_len_ms`.
- **Priority + Aging:** Picks the ready job with the highest `base_priority + wait_ms // step`.
  Tested with aging steps of 500 ms and 2000 ms.
- **Workloads:** `steady` (arrivals spread across ~95% capacity) and `burst` (all arrivals within 500 ms).
  Job counts: 20, 50, 100, 200 across seeds 11, 29, 47 (72 trials, 6,660 job records).

## Reproduce

```sh
PYTHONPATH=experiments/exp03 python3 -m unittest experiments/exp03/test_verify_results.py
python3 experiments/exp03/experiment.py --output experiments/exp03/results/wsl-run
python3 experiments/exp03/verify_results.py experiments/exp03/results/wsl-run
python3 experiments/exp03/plot_results.py experiments/exp03/results/wsl-run
```

## Results (200 jobs, mean across 3 seeds)

| Workload | Policy | Mean wait (ms) | Max wait (ms) |
|---|---|---:|---:|
| steady | SJF | 4,832.9 | 83,517.7 |
| steady | Priority + Aging (500 ms) | 14,989.9 | 47,493.0 |
| steady | Priority + Aging (2000 ms) | 14,883.5 | 47,240.3 |
| burst | SJF | 40,170.7 | 250,016.7 |
| burst | Priority + Aging (500 ms) | 120,510.7 | 257,547.7 |
| burst | Priority + Aging (2000 ms) | 121,560.1 | 258,047.7 |

- SJF minimizes mean waiting time on both workloads because short jobs finish first.
- Under steady load, the mean of each trial's maximum wait was 83.5 s for SJF. Aging reduced it to 47.2–47.5 s.

## Limits

This is a discrete-event simulation using estimated job lengths (`tests * tl_ms`).
Actual CPU execution time and OS preemption are not modeled here (DEC-09).
