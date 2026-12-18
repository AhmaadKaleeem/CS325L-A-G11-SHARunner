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

Measured on the source in `src/runner`:

| File | Lines | Note |
|---|---|---|
| `execute.cpp` | about 560 | `execute()` is one function of about 140 lines. It starts, supervises and reaps one child. |
| `ipc.cpp` | about 495 | Mixes frame parsing, the job queue, the compile step and the result writer. |
| `job_pool.cpp` | about 250 | 18 functions, longest 34 lines. |
| `resource_monitor.cpp` | about 240 | 10 functions, longest 44 lines. |
| Others | under 165 | Small and single-purpose. |

Strengths: one header and one source per responsibility, no global state outside `ipc.cpp`, comments that give the reason, and a test for each module. Docs list every wire frame and state.

Weaknesses, in order of cost:

1. `execute()` and `ipc.cpp` are too large. A new developer must read 140 lines to change one step. Split `execute()` into spawn, supervise and collect steps. Split `ipc.cpp` into `frames`, `submission` and `service`.
2. The wire format is documented but not enforced by one schema. Each side parses text by hand.
3. Tests rely on timing (50 ms sample, 500 ms grace). Run the gate script on a loaded host to find flaky ones.

Do these splits as their own commits, with the tests green before and after. Do not mix them with behaviour changes.

## Quality gate

`scripts/quality-gate.sh` builds the Runner plain, with AddressSanitizer and UndefinedBehaviorSanitizer, and with ThreadSanitizer. It runs the tests in each build, runs the slow burst test, then repeats the process tests `SOAK_RUNS` times (default 20). It fails if any run fails or leaves a Runner process. Run it before each merge.
