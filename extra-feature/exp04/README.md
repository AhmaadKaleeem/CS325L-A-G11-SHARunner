# EXP-04: cleanup time of Cancel and Clean Kill

## Question

How long does the Runner take to stop a cancelled program and all processes it started? Does the time depend on the number of processes or on the depth of the process tree?

## Method

A judged Python program builds a process tree, then the test sends `CANCEL` to the Runner. The test measures the time from the `CANCEL` frame to the `CLEANUP|id|test|CLEANED` frame. The tree has 1 to 64 leaf processes in a chain of depth 1, 4 or 8.

Two kinds of program run:

- **Polite.** The program keeps the default `SIGTERM` action. The group stops after `SIGTERM`.
- **Stubborn.** Every process ignores `SIGTERM`. The Runner must wait 500 ms and send `SIGKILL`.

Each case runs 5 times, 160 runs in total. After each run the test counts the processes that stay alive under the session folder.

## Reproduce

Build the Runner, then run the commands from this folder:

```sh
RUNNER=../../build/sharunner-runner python3 experiment.py --output results/run1
python3 plot.py results/run1
```

The sweep takes several minutes.

## Result

Result files are in `results/wsl-run/`: `trials.csv` (every run), `summary.csv` (median and maximum for each case) and `cleanup.svg` (the graph).

| Program | Median cleanup time | Range of medians |
|---|---:|---|
| Polite | 13 to 20 ms | grows slowly with process count |
| Stubborn | 514 to 517 ms | flat |

- All 160 runs ended with `CLEANED` and `remaining` equal to 0. No process stayed alive after any run.
- A stubborn program costs the 500 ms grace period plus about 15 ms. The number of processes and the depth of the tree do not change this.
- A polite program with 64 processes took 20 ms at the median. One run took 241 ms. The other four took 18 to 24 ms.
- The `reaped` count equals the processes in the tree plus the Runner's execution host process.

## Limits

- The test ran in WSL Ubuntu on one machine. The numbers show the shape of the result and not exact times on other hardware.
- The program tree uses `fork`. A process that calls `setsid` leaves the group and is not killed. This test does not cover that case. See [process management](../../docs/process-management.md).
- Another build ran for part of the sweep. The one slow run may come from that load.
