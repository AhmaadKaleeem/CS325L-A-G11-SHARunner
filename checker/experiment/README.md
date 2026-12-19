# EXP-02: FIFO vs LRU replacement for the test-data cache

Requirement G11-H-M6. `k` slots hold expected-output files; a miss is the experiment's page fault.

**This is a simulation.** The cache is not part of the judging path: `sha-compare` is given file
paths (M1) and reads the files itself. Whether a simulation is enough is still a proposal
(DEC-09) that the instructor has not confirmed.

## Run it

```sh
cmake -S checker -B build/checker -DCMAKE_BUILD_TYPE=Release
cmake --build build/checker
ctest --test-dir build/checker -R "cache|exp02" --output-on-failure
build/checker/exp02 > checker/experiment/results/exp02.csv
python3 checker/experiment/plot.py checker/experiment/results/exp02.csv checker/experiment/results
```

The recorded run used GCC 15.2.0, Release, Ubuntu 26.04 on WSL 2 (kernel 6.18.58.1), Intel
i5-8365U. Hit counts do not depend on the machine: the generator is built in (splitmix64), so the
CSV is the same everywhere. No runs failed or were discarded.

## Workload

| Setting | Value |
|---|---|
| Files | 8 problems x 6 tests = 48 expected-output files |
| Trace length | 12,000 file accesses for every pattern |
| Cache sizes | 2 to 32 slots |
| Seeds | 1 to 10; FIFO and LRU replay the same trace for each seed |

| Pattern | Meaning |
|---|---|
| `full` | A submission reads all 6 tests of a random problem, in order |
| `failfast` | As above, but each test fails with probability 0.3 and ends the submission |
| `popular` | `failfast`, with problems chosen by Zipf's law (s = 1): one problem dominates |
| `random` | Every access is an independent random file. A control with no locality |

## Results

[Hit ratio](results/hit_ratio.svg), [page faults](results/misses.svg),
[difference](results/lru_minus_fifo.svg), [raw numbers](results/exp02.csv).

Hit ratio in percent (FIFO / LRU):

| Slots | full | failfast | popular | random |
|---|---|---|---|---|
| 4 | 0.0 / 0.0 | 7.5 / 7.5 | 12.1 / 12.4 | 8.3 / 8.3 |
| 8 | 12.5 / 12.5 | 18.2 / 18.8 | 27.4 / 29.2 | 16.7 / 16.6 |
| 16 | 25.2 / 25.2 | 37.5 / 39.3 | 49.5 / 53.8 | 33.4 / 33.4 |
| 24 | 50.0 / 50.1 | 55.1 / 58.6 | 66.4 / 71.4 | 49.9 / 50.0 |
| 32 | 62.4 / 62.8 | 71.5 / 75.3 | 79.6 / 84.3 | 66.6 / 66.5 |

## What it shows

- **`popular` and `failfast`: LRU is better**, by up to about 5 and 4 points. Some files are used far
  more often than others (the popular problem, and the first tests of every problem). LRU keeps a
  file because it was just used. FIFO evicts by age even if the file is in constant use. In these two
  patterns LRU's gain is positive for every seed once there are 6 or more slots.
- **`full`: a tie.** A submission reads 6 files in a fixed order. Below 6 slots each file is evicted
  before it is wanted again, so nothing hits under either policy. Above that the cache holds whole
  problems, which is why the curve rises in steps of 6 slots. From 6 to 11 slots the two are
  identical; from 12 slots up they differ slightly, and the sign changes from seed to seed.
- **`random`: a tie**, near `k / 48` for both, as expected when the past says nothing about the next
  access.
- With 32 slots for 48 files, neither policy can reach 100%.

FIFO can also get worse with more slots (Belady's anomaly). The unit test reproduces it on the
textbook string `1 2 3 4 1 2 5 1 2 3 4 5`: 9 misses with 3 slots, 10 with 4.
