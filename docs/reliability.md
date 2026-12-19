# Runner reliability, threat model and maintainability

This page records what the Runner defends against, what it does not, and how to check it. It is a proposal until Haris and Sherbaz agree on the shared frames it mentions.

## Threat model

The Runner runs code that students wrote. Treat that code as hostile. Treat the Contest and Checker peers as faulty, not hostile.

| Actor | Can do | Defence | Test |
|---|---|---|---|
| Judged program | Signal the helper or the Runner | PID namespace hides them | `runner_isolation` |
| Judged program | List host processes, read `tests/`, or change the output or program of another submission | Private `/proc` and a tmpfs over the session directory. Only the own workspace stays | `runner_hardening` |
| Judged program | Read secrets from the environment of the Runner | Minimal environment | `runner_hardening` |
| Judged program | Write a huge file or a core file | `RLIMIT_FSIZE` 16 MiB (SIGXFSZ), `RLIMIT_CORE` 0 | `runner_hardening`, `execute` |
| Judged program | Stop the compiler with a macro bomb | Compile limits. The result is CE, not IE | `runner_hardening`, `prepare` |
| Judged program | Fork bomb | `RLIMIT_NPROC` 4096, deadline, jail kill | `runner_isolation` |
| Judged program | Escape with `setsid` or a double fork | Jail: the kernel kills all members | `runner_isolation`, `runner_ipc` |
| Judged program | Fill memory in a child process | Monitor sums the whole process tree | `resource_monitor`, `runner_limits` |
| Judged program | Ask for more memory than exists | Kernel refuses, init sees ENOMEM, verdict is MLE | `runner_limits` |
| Judged program | Sleep or block to hold a slot | Elapsed-time limit `2 × limit + 1 s` | `runner_limits` |
| Judged program | Ignore TERM | KILL after 500 ms | `execute`, `runner_slots` |
| Judged program | Write without limit | 8 MiB output cap, then IE | `execute`, `runner_ipc` |
| Custom program | Write without limit | 8 MiB output cap. The Runner stops it and answers OLE with the first 8 MiB kept | `runner_custom_events`, `runner_custom_extra` |
| Faulty peer | Send bad, huge or repeated frames | Reject, drop or reply IE. The service stays up | `runner_adversarial` |
| Faulty peer | Send a missing, looping or non-regular source | IE reply, or silent drop for a symlink | `runner_adversarial` |
| Faulty peer | Send more than 256 queued jobs | Stop reading the FIFO until the queue drains | `runner_adversarial_slow` |
| Faulty peer | Cancel at the same instant a job ends | One CLEANUP result, no stop | `runner_adversarial` |

### Known limits

- **No jail.** Some hosts block user namespaces. The Runner prints a warning and falls back to process-group cleanup. A program can then signal the Runner and escape by `setsid`. Set `SHARUNNER_REQUIRE_JAIL=1` on a judging host.
- **Memory sampling.** The monitor reads memory every 50 ms. A program can exceed the limit for less than one sample. `RLIMIT_AS` (limit + 256 MiB) is the hard stop for fast growth, and the denied-request check turns that stop into MLE.
- **Memory check support.** The denied-request check needs `ptrace` and `seccomp` and runs on x86-64 and AArch64. Elsewhere, a failed allocation shows as a runtime error.
- **CPU sampling.** TLE for a compute loop arrives up to 50 ms after the limit. CPU time of a descendant that already exited is counted only after its parent reaps it.
- **Blocked programs.** A program that sleeps is stopped at `2 × limit + 1 s`, not at the limit.
- **Network and files.** The jail does not hide the network. It hides the session directory but not `/tmp` or the rest of the file system. Add a network namespace if the course requires it.
- **Mount namespace.** The jail needs a private `/proc` and a tmpfs. A host that refuses them has no jail, and `SHARUNNER_REQUIRE_JAIL=1` stops the Runner there.
- **Process tree sampling.** The monitor reads at most 1024 processes per sample. A tree larger than that is a fork bomb, which `RLIMIT_AS`, the task limit and the deadline end.

## CAP view

CAP describes a store with replicas that a network partition can split. The Runner is one process tree on one host. It has no replicas, so CAP does not apply inside it.

CAP is a useful lens at the boundary between the Contest, the Checker and the Runner. Treat a peer that is silent or has crashed as a partition. The Runner then chooses consistency over availability:

- It never invents a verdict. If it cannot judge a job, it sends `IE`.
- It never sends the same result twice. A duplicate request is dropped.
- It stops reading new work (backpressure) instead of dropping work from a full queue.
- If a helper dies in an unknown state, the Runner stops and does not send further results (ADR-002).

The Contest owns the durable record. It must retry after `IE`. The Runner keeps no state that survives a restart, by design. A compile that a limit stops (time, memory, signal) is `CE`, not `IE`, so the Contest does not retry it.



## Maintainability

Start with the root build in [Testing](testing.md#integrated-build). It builds the services next to `sharunner-gui` and registers both integration suites. Standalone service builds remain available for local debugging.

The 200-submission Runner–Checker burst returned the expected verdict once for every submission. It took 35.1 seconds in WSL, at 5.7 submissions/s. Observed FIFO verdict latency was 28.4 s at p50 and 34.8 s at p95. End-of-run descriptor counts were 17 for Runner and 8 for Checker. This burst used a harness for Contest and GUI and ran on a host with concurrent build activity.

A second WSL run drove three batches of 100 through Contest, Runner, Checker, and Scorer in one session. All 300 unique submissions returned the expected verdict within 5.91 seconds. The workload included 102 AC, 99 WA, and 99 CE submissions with two tests per problem. Batch p95 latency ranged from 1.94 to 1.97 seconds. The harness drained the service pipes in place of Qt. Sampled peak RSS was 4.8 MiB for Runner, 6.1 MiB for Checker, and 4.8 MiB for Contest. Their sampled peak descriptor counts were 123, 10, and 9.

Use these findings to prioritize the next changes:

1. Verify overload end to end through Contest and the GUI. Track queue depth, p95 latency, peak RSS, descriptors, and workspace size throughout the run. Test repeated batches in one session to expose growth.
2. Bound retention of completed Checker evaluations. `module2-242790/checker/src/engine.c` holds a session-long list and scans it by submission ID. Preserve duplicate verdict suppression when reclaiming records.
3. Move CPU and output supervision apart from launch setup and cleanup in `module1-242820/src/runner/execute.cpp`. Keep FIFO dispatch and submission policy separate in `module1-242820/src/runner/ipc.cpp`. Test changes through existing service interfaces.
4. Finish shared codec use at the service boundaries. Compare accepted frame sets and failure handling before replacing any local parser.

Measured on the source in `module1-242820/src/runner`:

| File | Lines | Note |
|---|---|---|
| `execute.cpp` | about 660 | Combines launch, child supervision, resource accounting and cleanup. |
| `ipc.cpp` | about 650 | Mixes frame parsing, the job queue, the compile step and the result writer. |
| `job_pool.cpp` | about 250 | 18 functions, longest 34 lines. |
| `resource_monitor.cpp` | about 240 | 10 functions, longest 44 lines. |
| Others | under 165 | Small and single-purpose. |

Strengths: focused modules for the job pool and resource monitor, explicit service entry points, and tests at the process and protocol boundaries. The docs list the shared wire frames and state transitions.

Weaknesses, in order of cost:

1. `execute()` and `ipc.cpp` are too large. A new developer must read 140 lines to change one step. Split `execute()` into spawn, supervise and collect steps. Split `ipc.cpp` into `frames`, `submission` and `service`.
2. The wire format is documented but not enforced by one schema. Each side parses text by hand.
3. Tests rely on timing (50 ms sample, 500 ms grace). Run the timing-sensitive suites serially on a quiet host. Run the load scenarios separately to measure behavior under contention.

Do these splits as their own commits, with the tests green before and after. Do not mix them with behaviour changes.

## Quality gate

`scripts/quality-gate.sh` builds the Runner plain, with AddressSanitizer and UndefinedBehaviorSanitizer, and with ThreadSanitizer. It runs the tests in each build, runs the slow burst test, then repeats the process tests `SOAK_RUNS` times (default 20). It fails if any run fails or leaves a Runner process. Run it before each merge.
