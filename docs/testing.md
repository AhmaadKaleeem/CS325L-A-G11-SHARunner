# Testing

## Integrated build

Build from the repository root in WSL Ubuntu as an unprivileged user. Root CTest registers the real Runner–Checker test and the Runner–Checker–Contest–Scorer test. The latter also exercises Qt supervisor startup and shutdown when Qt 6 is available.

```sh
cmake -S . -B build
cmake --build build -j4
ctest --test-dir build -R '^(runner_checker|full_stack|shell)$' --output-on-failure
LOAD=200 ctest --test-dir build -R '^runner_checker$' -V
```

Stop other judge sessions first. Tests that use `/tmp/sharunner` share a CTest resource lock within one build. Avoid running them concurrently from separate build directories.

Use the [mocks](integration-contracts.md#independent-mocks) before service integration. Run process, timer and signal tests on Linux. The full academic acceptance cases remain planned.

## Runner IPC evidence (G11-A-M2)

Run these commands in WSL Ubuntu as a normal user:

```sh
cmake -S . -B build-m2
cmake --build build-m2
ctest --test-dir build-m2 --output-on-failure
python3 docs/contract-tests/verify.py --check-fixtures
```

Verified on 17 December 2026 with WSL2 Linux 6.18.33, GCC 15.2 and CMake 4.2. All three CTest suites passed. The fixture tool validated all 16 fixture definitions.

| Check | Evidence from the Runner tests |
|---|---|
| Helper pipes | Both standard streams are pipes. The child wrote 512 KiB before reading 512 KiB. Runner captured the exact 1 MiB output and reaped the child. |
| CT-01 and CT-02, Runner | Mock peers use real FIFOs. Runner waits for LF, accepts combined frames, rejects overlong and forbidden input, and retries a complete reply under backpressure. |
| CT-03 and CT-04, Runner | Duplicate SUB and RUN frames produce one reply per operation. Invalid code emits CE. Invalid test artifacts and output over the cap emit IE. |
| AT-01, Runner | A compiled C++ sum program ran through the Runner FIFOs. Outputs `42`, `-1`, and `0` matched the expected files byte for byte. Runner reported CPU and RSS and reaped each child. GUI display remains unverified. |
| AT-02, Runner | A compiled C++ infinite loop with a 1 s limit returned TLE in 1,001.1–1,001.8 ms across five runs. The Runner reaped the child before sending each reply. The same test took 2,047.8 ms before the wall-clock fix. |
| AT-02 resistant variant | A sleeping child ignored SIGTERM. The Runner sent SIGKILL after the 500 ms grace and reported TLE at 1,502.2 ms. The child was reaped. |

For a local session, start `sharunner-runner [session-root]` after the session owner creates the three Runner FIFOs. The default root is `/tmp/sharunner`. Stage source under `stage/<id>/` and input under `tests/` inside that root. The executable uses the proposed wire formats. It runs up to two jobs, allows 1 s for each FIFO reply, and caps captured stdout at 8 MiB per child. An oversized capture reports IE and discards the partial output. An infrastructure failure of the compile step sends `COMPILED|id|IE|-` and the service keeps running.

The live tests cover the Runner side of the contracts. Checker verdicts, scoring, GUI supervision, process-group cancellation and coordinated shutdown require later phases. DEC-07, DEC-08, DEC-10 and DEC-15 remain proposed.

## Runner signal evidence (G11-A-M3)

Run `ctest --test-dir build-m2 -R '^(signals|runner_ipc)$' -V` in WSL Ubuntu. Both tests passed five consecutive runs on 17 December 2026.

| Check | Observed result |
|---|---|
| SIGCHLD and reaping | The dispatcher recorded 25 real child exits once each. It preserved exit codes and collected RSS. Stopping a child did not wake the dispatcher. No child remained. |
| CT-10, Runner SIGINT | The live Runner inherited blocked SIGINT and SIGCHLD. It unblocked both. SIGINT during a TERM-resistant run reaped the child and stopped Runner in 516.6–518.3 ms. Runner did not dispatch the queued test. The three session FIFOs remained. |
| AT-02 regression | The live Runner returned TLE in 1,001.8–1,002.1 ms across five runs and reaped the child before replying. |

These tests cover the Runner side of CT-10 and child reaping for CT-13. See the full-stack evidence below for the GUI shutdown handshake. Instructor approval for `wait4(-1, ..., WNOHANG)` remains pending under ADR-002.

## Runner thread evidence (G11-A-M4)

Verified in WSL Ubuntu as Ahmad. All five CTest suites passed. The signal, monitor and live FIFO suites each passed five consecutive runs. The fixture tool checked all 16 contract definitions.

| Check | Observed result |
|---|---|
| Monitor and dispatcher | The live test observed both worker threads. The monitor test sampled about 8 MiB from `/proc` and signaled a 200 ms deadline at 200 ms. The next watch received no stale expiry. |
| AT-02 and sleeping child | The compiled busy loop returned TLE in 1,000.6–1,000.9 ms. The sleeping child returned TLE in 1,002.1–1,004.8 ms with 8–13 ms of CPU. Neither left a child process. |
| Shutdown | SIGINT escalated a TERM-resistant direct child, reaped it, skipped queued work and stopped the service in 518.3–519.6 ms. |
| M1 regression checks | A self-sent SIGXCPU reports the signal. A compiler crash reports infrastructure failure. A stalled compiler produced IE at 10.006 s through the real FIFO service without a CE reply. |

## Runner group cleanup evidence (G1, Runner side)

Verified in WSL Ubuntu on 17 December 2026. All five CTest suites passed.

| Check | Observed result |
|---|---|
| Descendant outlives program | A program exited 0 and left a SIGTERM-ignoring `sleep` that held stdout. The run returned `EXIT:0` in 560 ms. The group was clean and the descendant was gone. |
| TLE with descendant | A busy loop with a SIGTERM-ignoring descendant returned TLE in 1,560 ms at a 1 s wall limit. The group was clean and the descendant was gone. |

| Session escapee | A descendant called `setsid()` and ignored SIGTERM. The program exited 0. Cleanup found it as an adopted orphan, killed it and reaped it. `reaped` was at least 2. |
| Cancel | `CANCEL` on stdin stopped a TERM-resistant program and a `setsid` descendant. The Runner sent `CLEANUP` TERMINATING, then CLEANED with `reaped` 2 and `remaining` 0. It sent no RES. Repeated cancel was silent. A queued RUN of the cancelled id was dropped. An unknown id got `CANCEL_ACK ... UNKNOWN`. |
| Early LIMIT | A looping test sent `LIMIT|id|test|TLE` before its RES. The hook ran once. |
| Early MLE | A program that held 100 MiB with a 50 MiB limit was stopped and reported MLE in 64–163 ms. |

See [process management](process-management.md) for the remaining limits.

## Runner slot evidence (G11-A-M5)

Run `ctest --test-dir build-m2 -R '^runner_slots$' -V` in WSL Ubuntu. The test uses the built Runner and real FIFOs. A gate holds each program until the test releases it.

| Check | Observed result |
|---|---|
| Ten queued executions | Five pairs overlapped. Each pair held both slots while the next queued job waited. Each job returned a unique result. One program crashed and the queue still finished. |
| Cancel and recovery | A queued cancellation never launched. An active cancellation held its slot through TERM grace and cleanup of an escaped descendant. The other job stayed alive. A waiting job reclaimed the freed slot. |
| Shutdown with both slots active | SIGINT reaped both active jobs, joined the workers and left the session FIFOs for their owner. |
| Execution-helper crash | Killing one helper stopped admission before the third job launched. Runner exited with an infrastructure error after both active trees were gone, including the escaped descendant. |

This is Runner evidence for CT-13. Integrated Checker and GUI behavior requires their real services.

## Contract cases

Feed each producer the listed stimulus, collect ordered messages and durable or visible effects, and compare with the expected outcome. A mock observes direction, duplicates, ordering and terminal effects. A case may permit unrelated READY or diagnostic output. Freeze the current session and use distinct submission IDs per case.

| ID | Given and stimulus | Expected wire or state effect |
|---|---|---|
| CT-01 | Feed one SUB split at a delimiter across reads, then two complete RUN frames in one read on the appropriate channel | Exactly one decoded SUB and two RUN parses in input order. No parse before LF |
| CT-02 | Feed overlong line, embedded CR, missing field, forbidden path, unknown opcode, then a valid line. Simulate EAGAIN then writable | Reject malformed input without partial dispatch. Resynchronize at LF. Retry whole output frame once within the deadline. Send one copy |
| CT-03 | Contest emits SUB twice. Runner reports COMPILED OK. Checker sends RUN for test 1; Runner reports EXIT:0; comparator reports equal | One execution, one AC delivery, one scoring effect. A repeated RES or VERDICT leaves scores and queues unchanged |
| CT-04 | COMPILED CE, or RES with nonzero exit, unexpected signal, explicit TLE, explicit MLE, or IE tested independently | Exactly CE, RE, RE, TLE, MLE or IE respectively. No compare on these paths. Clean EXIT:0 mismatch separately yields WA |
| CT-05 | Press Cancel twice with same request first while queued, then in a separate run while running; deliver stale RES and VERDICT | One accepted cancel and cleanup sequence. No score or post-suppression compare. Existing comparison report discarded. RELEASE only after leases close |
| CT-06 | Contest commits a valid verdict before processing Cancel. In a second case process Cancel before verdict | First case TOO_LATE and score at most once. Second case Cancelled and score unchanged |
| CT-07 | Send Runner LIMIT at wall expiry followed by final RES after grace and reaping | Publish one TLE, show Terminating, then Cleaned only after confirmed cleanup. Preserve final CPU/RSS metrics. Session records FAILED separately if cleanup cannot be verified |
| CT-08 | Crash Runner during active judging with both O_RDWR endpoints still held by survivors. Repeat failure callback | One SERVICE_DOWN, one IE, no WA and a GUI error. Drop late verdicts. No dependence on FIFO EOF |
| CT-09 | Crash Checker with pending Run Code and judged work | Judged work Interrupted, no fabricated verdict. Runner stops affected judged executions. Custom path remains separate until the agreed session policy drains it |
| CT-10 | Start services in differing orders, delay one READY, then SIGINT during active tests and timer | No admissions before all READY and START. Admission closes on shutdown. Each service stops and reports once. GUI unlinks only after exits |
| CT-11 | Prepare submissions for two different manifests, swap their artifact paths, then release a valid artifact while comparator still holds it | Each Checker gets the right inventory. Reject cross-ID path. Defer removal until all leases close |
| CT-12 | Kill scorer after one committed verdict, restart, replay history, then deliver a duplicate and one new verdict | Old helper reaped. Fresh scorer reconstructs exactly one prior effect. Only the new verdict changes standings |
| CT-13 | Queue 10 jobs with simultaneous exits, cancellation during Starting and delayed cleanup | Maximum two live slots. One reaping record per child. No signal before confirmed group identity. Release a slot exactly once after cleanup |
| CT-14 | SIGUSR1 while Checker's detached comparators run, then request shutdown | Queue status arrives via dispatcher. No STOPPED until active comparator count is zero |
| CT-15 | Submit immediately before, exactly at, and one second after deadline without waiting for SIGALRM tick | First can be admitted. Boundary and late submissions are Late and do not reach Runner |
| CT-16 | Inject a fake monotonic timeout, silent control channel and an unknown/stale execution result | Timeout is bounded and yields agreed infrastructure handling when service silence is confirmed. Unknown result never scores or advances another ID |

Wire and expected-observation fixtures are in [contract-tests](contract-tests/README.md). The full contract transcripts require adapters for the integrated services.

## Acceptance tests

AT-01 to AT-11 are the end-to-end checks from the [course specification](academic/G11_Specification_Revised.pdf) §6. Each is owned by one member or by the group.

| ID | Owner and scenario | Required evidence |
|---|---|---|
| AT-01 | Ahmad, valid C++ custom input | Correct output and displayed time/memory; measured child reaped |
| AT-02 | Ahmad, infinite loop at 1 s limit | TLE within 1.2 s and no leftover process. Log verdict, cleanup and resistant variant separately pending DEC-07 |
| AT-03 | Ahmad, tickstest | CPU ticks rise while busy and stay unchanged while asleep within the agreed boundary oracle |
| AT-04 | Haris, trailing spaces | Ignore-trailing-space mode yields AC. Real mismatch reports first differing line |
| AT-05 | Haris, kill Runner mid-evaluation | IE and visible GUI error. No WA. Demonstrate approved replacement for the FIFO-close trigger |
| AT-06 | Haris, forkcnttest | Three successful forks and one induced failure report 3 |
| AT-07 | Sherbaz, AC and WA in active contest | Correct solved count and 20-minute penalty under approved scoring rules |
| AT-08 | Sherbaz, submit 1 s after closing | Late and unchanged standings |
| AT-09 | Sherbaz, runqtest with four busy children | Count equals synchronized or quiescent scan of proc[] |
| AT-10 | Group, Ctrl+C with runs and timers active | All services exit, four FIFO paths gone, no zombie or orphan in managed test tree |
| AT-11 | Group, kill Checker during submission | GUI remains responsive and shows Interrupted. No invented verdict |

Additional process evidence covers C and Python paths, pressure on both slots, high output pipe draining, denied path access, reap-on-shutdown, shared UID quota behavior, CE/RE/MLE, and no leftover managed members on repeated cancellation. Keep raw logs and elapsed/CPU units with the test IDs.

## Required experiments

| Owner and ID | Inputs | Outputs |
|---|---|---|
| Ahmad [EXP-01](../graphs/exp01/README.md) | FCFS vs RR over the two execution slots, 10–200 jobs, 10/50/100 ms quantum | Mean wait and turnaround in ms |
| Haris EXP-02 | FIFO vs LRU test-data cache, 2–32 entries and different expected-output access patterns | Hit ratio and misses (the page-fault analogue) |
| Sherbaz EXP-03 | Priority+Aging vs SJF, steady versus closing burst, estimated size = test count × time limit | Mean and max queue wait |
| Group EXP-04 | 1–64 spawned processes, depth 1–8, including controlled TERM-resistant programs | Cleanup latency and percent of runs with zero remaining members, plus actual reap count |

Use identical configured arrivals and durations for each policy in a comparison. Archive the workload definitions, configuration, results and graphs. Document seeds, machine, software revision and failed runs. The academic experiment methodology remains subject to DEC-09 and DEC-07.

## Limits and lifetime evidence

`runner_limits` runs 12 cases. It checks that a refused allocation gives MLE for C, C++ and Python and that a handled failure does not. It checks that threads and forks with large blocks still work, that a busy machine gives no false TLE (twice as many busy processes as cores), that a sleeping program stops at `2 × limit + 1 s`, that a busy loop stops at the CPU limit, and that a Runner stops when its parent process ends. The AT-02 rows above that give a sleeping child TLE at 1 s are from before 18 December 2026. A sleeping child now gets TLE at 3 s for a 1 s limit. The busy-loop case is unchanged.

## Adversarial and isolation evidence

Run `ctest --test-dir <build> -R 'runner_adversarial|runner_isolation'`. `runner_adversarial` sends hostile frames and cancel races. `runner_isolation` runs programs that signal the helper and the Runner, and a fork bomb under `ulimit -u 1500`. `runner_adversarial_slow` sends 1,100 frames and has the label `slow`. Run `scripts/quality-gate.sh` for the sanitizer and soak checks. See [reliability](reliability.md).

### Custom runs and the Run Code panel

Run `ctest --test-dir <build> -R 'runner_custom|runcode'`. `runner_custom` sends `CUSTOM` frames to the real Runner: echo, Python, compile error, time limit, exit code, cancel, bad stage path and repeated id. `runcode` runs 28 headless tests with `QT_QPA_PLATFORM=offscreen`: frame splitter, controller event orders, theme contrast, highlighter and panel states. `runcode_integration` drives the real Runner through the panel controller. It includes the "GUI never blocks" check (a 10 ms timer never late by 100 ms). These tests need Qt 6 Widgets and Test.

## Runner and Checker together

`app/tests/integration/runner_checker_test.py` starts the real Runner and the real Checker on shared FIFOs. The test acts as Contest (it sends `SUB` and reads `VERDICT`) and as the GUI (Checker stdin and stdout). Nothing else is mocked.

Build from the repository root, then run the test in WSL Ubuntu. The test uses `/tmp/sharunner` and refuses to run while that directory exists.

```sh
cmake -S . -B build && cmake --build build
ctest --test-dir build -R '^runner_checker$' -V
```

Verified on 19 December 2026. All 12 cases passed in three consecutive runs of about 3 s each.

| Case | Result |
|---|---|
| Correct C and C++ programs | `AC 3/3` |
| Wrong output | `WA 0/3` |
| Compile error | `CE` |
| Infinite loop, 500 ms limit | `TLE` |
| `abort()` and `return 1` | `RE` |
| 400 MiB allocation, 64 MiB limit | `MLE` |
| Unknown problem | `IE` |
| 12 concurrent submissions | One verdict for each id, all correct |
| Cancel of a running submission | `CANCEL_ACK ... STOPPED` |
| After all cases | Both services still run and judge a new submission |

See `full_stack` for Contest, Scorer, and coordinated Qt supervisor shutdown.

## Contest, Scorer, Shell and Full-Stack evidence (G11-S-M1 to M7, G3)

Verified on 19 December 2026 in WSL2 Ubuntu (GCC 15.2, CMake 4.2.3, Qt 6.10.2):

- **Scorer and Contest (`contest/`)** cover scoring, scorer replay, Cancel races, late rejection, and atomic standings save. The burst test checks 300 unique forwarded submissions and 300 terminal updates. It also stops the scorer and verifies replay and reaping.
- **Contest sanitizer runs** passed all three standalone tests under ASan+UBSan and TSan. The ASan run set `ASAN_OPTIONS=detect_leaks=0`.
- **Qt Shell (`shell`):** Offscreen Qt tests covered scoreboard updates, Cancel and cleanup reporting, panel-before-`RELEASE` ordering, and window close. The supervisor refused an existing session directory. With real services, the UI showed `IE (0/3)` after Runner death and `Interrupted` after Checker death.
- **Full stack (`full_stack`):** Real services scored submissions, replayed scorer history, handled Cancel, and rejected late admission. During active judging, SIGINT shut down the Qt supervisor and its descendants and removed the session FIFOs. The standings snapshot survived removal of the session root.
- **Shutdown soak** passed 20 consecutive runs with `ctest --test-dir build -R '^full_stack$' --repeat until-fail:20 --output-on-failure`. The GUI installs its signal handlers before starting services.
- **WSLg smoke test** opened the window with the Wayland backend. SIGINT exited successfully, preserved the standings snapshot, and removed the session root.
- **EXP-03 (`graphs/exp03/`):** 72 trials and 6,660 job records verified by `verify_results.py` and `test_verify_results.py`.
- **xv6 (`patches/getrunnablecount.patch`):** Applied to pinned MIT xv6-riscv in WSL. QEMU passed the single-hart `proc[]` scan with four busy children and the normal three-hart `runqtest`. Removing the RUNNABLE decrement made the scan fail. The shared three-syscall image remains pending.

The Runner passed the 1,100-submission compile burst. AT-02 returned TLE in 1,009 ms wall time and reaped the child. The full `runner_fault_resource` suite still fails when the live Runner receives a 64 MiB address-space limit. The custom run can lose its terminal reply while Runner stays alive. The failing case passed by itself. The full project gate remains open.

## Product folder migration (24 December 2026)

A clean WSL build with Qt passed all 43 CTest cases and all 16 contract fixtures. Coverage included G11-A-M2 (`runner_ipc`), G11-S-M1 (`score`, `score_cli`), G11-S-M2 (`contest_service`) and service integration (`runner_checker`, `shell`, `full_stack`). Reconfigure old build directories before using the renamed paths.
