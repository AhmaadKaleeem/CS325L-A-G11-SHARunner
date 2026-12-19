# SHA Runner: Scope by Module

Project G11, Operating Systems Lab (CS-325L), Air University Islamabad, BSCS V-A.
Source of truth: revised specification dated 8 December 2026 (supersedes 29 November 2026). See the local [revised PDF](G11_Specification_Revised.pdf).
Instructor approval fields are blank in the available copy. Do not assume formal approval.

The member assignments below are maintained in this shared file. Standalone responsibility files were unavailable during documentation initialization. Review shared decisions in the [decision register](../decisions.md).

Labels used below:
- **SPEC**: required by the submitted specification.
- **DECIDE**: unresolved, needs an explicit decision recorded in `docs/decisions.md`.
- **EXTRA**: engineering improvement, not required.
- **RESEARCH**: optional, after academic deliverables.

## Team and ownership

| Member | Reg. no. | Primary module | Shared feature | xv6 syscall |
|---|---|---|---|---|
| Ahmad Kaleem Bhatti | 242820 | Compiler and Runner | Cancel and clean kill | `getcputicks()` |
| Muhammad Haris | 242790 | Checker and Test Manager | FIFO message format, shared IPC library | `getforkcount()` |
| Muhammad Sherbaz Zafar | 242835 | Contest and Scoreboard | Qt main window, SIGINT shutdown coordinator | `getrunnablecount()` |

Each member implements mechanisms M1 to M7, one algorithm experiment, and one xv6 syscall. Ahmad owns the Runner modules below and must understand the whole system.

## Constraints (SPEC)

- Linux/POSIX, Qt desktop GUI, single machine, multi-process.
- Executables: `sharunner-gui`, `sharunner-runner`, `sharunner-checker`, `sharunner-contest`; helpers `sha-compare`, `sha-score`.
- GUI supervises the three services with QProcess.
- Languages: C, C++, Python only.
- Not required, do not build: web app, cloud, microservices, Kubernetes, distributed judge, Java/Rust/Go.
- Build tool, Qt version, persistence and repository layout: engineering decisions (DECIDE).

## Delivery planning

Use the [implementation roadmap](../roadmap.md) and [approval register](../decisions.md). The earlier scheduling note listed 19 December 2026. Confirm the due date and deliverables with the instructor. The revised PDF supplies the mandatory scope.

## Ahmad's modules

### G0 Repository, protocol and decision log

- **Goal:** shared base all three members build on.
- **In scope:** repository layout, build system, `docs/ipc-protocol.md`, `docs/decisions.md`, `docs/testing.md`, `/tmp/sharunner/` creation rules.
- **DECIDE:** FIFO ownership (who creates and deletes), delimiter escaping, path validation, partial-read buffering, malformed and duplicate message handling, cancel message format, termination-reason encoding, unique submission and execution IDs, workspace permissions.
- **Acceptance:** fresh clone builds with one command; each FIFO has one owner and one documented message set.
- **Skills:** `system-design`, `codebase-design`, `domain-modeling`, `git-workflow-and-versioning`.

### R1 Processes (M1)

- **Goal:** run a prepared program in a child with limits, and collect its fate. Start here.
- **SPEC:** `fork()`, `setrlimit()`, `execvp()`, `wait4()`. Child applies `RLIMIT_CPU`, `RLIMIT_AS`, `RLIMIT_NPROC` before exec. Parent collects exit status, CPU time (ms), max RSS, outcome. Per-submission workspace `/tmp/sharunner/run/<id>`.
- **Languages:** C and C++ compile first (CE on failure). Python needs a run command and syntax or preparation error handling. DECIDE exact commands and compile policy.
- **DECIDE:** one authoritative reaper. Spec names both `wait4()` and `waitpid(-1, WNOHANG)`; two consumers race for the same status. Fork from a multithreaded service: child path before `exec` must avoid locks and non-async-signal-safe calls.
- **Out of scope:** security sandbox. Limits and process groups are not one.
- **Acceptance:** correct, wrong, crashing and looping programs each report the right outcome; no zombies after a run.
- **Evidence:** raw per-run records (see [testing](../testing.md)).
- **Skills:** `tdd`, `diagnosing-bugs`, `security-and-hardening`.

### R2 IPC (M2)

- **SPEC:** unnamed pipes Runner to execution helper stdin and helper stdout to Runner. Incoming FIFOs `contest_to_runner.fifo`, `checker_to_runner.fifo`. Outgoing FIFO `runner_to_checker.fifo`. `poll()` over incoming channels.
- **Rules:** one newline-terminated line per message, under `PIPE_BUF` (4096), FIFOs opened `O_RDWR`, paths in messages never contents, infrastructure failure maps to IE never WA.
- **DECIDE:** pipe deadlock avoidance (drain output while child runs, never wait for exit before reading), output size cap, partial reads, backpressure, peer-death detection. `O_RDWR` means a holder's own write end blocks EOF, so use supervision or timeouts.
- **Acceptance:** large-output program does not hang; truncated and malformed messages do not crash the service.
- **Skills:** `api-and-interface-design`, `tdd`, `diagnosing-bugs`.

### R3 Signals (M3)

- **SPEC:** `SIGCHLD` with `SA_NOCLDSTOP`; handler writes one byte to a self-pipe; dispatcher collects status. `SIGINT` sets a `sig_atomic_t` stop flag.
- **Rules:** handlers never lock mutexes, touch Qt, or do complex I/O.
- **DECIDE:** how the self-pipe dispatcher and the single reaper from R1 fit together.
- **Acceptance:** many children exiting at once are all reaped exactly once; SIGINT stops the service cleanly.
- **Skills:** `tdd`, `diagnosing-bugs`.

### R4 Threads (M4)

- **SPEC:** execution dispatcher thread and resource monitor thread. Monitor stack 256 KB via `pthread_attr_setstacksize()`. Monitor reads `/proc/<pid>/status` every 50 ms and enforces the wall-clock limit.
- **DECIDE:** timing policy. `RLIMIT_CPU` is whole seconds but limits are in ms; CPU time and wall time differ; use monotonic clocks; 50 ms polling gives about 50 ms precision. Stated policy needed for the TLE test.
- **Acceptance:** thread shutdown is joinable and leaves no running thread; monitor catches a looping program within the stated tolerance.
- **Skills:** `observability-and-instrumentation`, `performance-optimization`, `diagnosing-bugs`.

### R5 Synchronization (M5)

- **SPEC:** counting semaphore `run_slots = 2`; mutex over the job queue and `active_jobs[]`.
- **DECIDE:** lock order, release of a slot on every exit path (including crash and cancel), no sleeping while holding the mutex.
- **Acceptance:** with 10 queued jobs never more than 2 run; no deadlock under stress; slot count returns to 2 after every run.
- **Skills:** `tdd`, `diagnosing-bugs`.

### R6 Scheduling experiment (M6)

- **SPEC:** compare FCFS and Round Robin on queued execution jobs and the two slots. Jobs 10 to 200; RR quantum 10, 50, 100 ms. Measure average waiting and average turnaround time; graphs required.
- **DECIDE:** simulation or real preemption of execution jobs. A FIFO queue is not Round Robin. Linux already schedules the CPU, so define the scheduling unit and how it interacts with two slots before coding.
- **Acceptance:** reproducible from stored configuration; graphs for both metrics; results explained against theory.
- **Evidence:** workload files, seeds, raw measurements.
- **Skills:** `performance-optimization`, `research`.

### R7 Run Code GUI panel (M7)

- **SPEC:** language selector, source editor, custom input, compilation errors, program output, time (ms), memory (KB), status, cancel button.
- **Acceptance:** all fields shown; GUI never blocks during a run; cancel works.
- **Skills:** `codebase-design`, `code-review`. (`frontend-ui-engineering` is web-oriented and not copied here.)

### X1 xv6: `getcputicks()`

- **SPEC:** return CPU ticks used by the calling process. Add `cpu_ticks` to `proc.h`; zero in `allocproc()`; increment the running process in `usertrap()` and `kerneltrap()` on timer interrupts; syscall and user wrapper.
- **Test:** `tickstest`. Ticks rise in a busy loop and do not rise while sleeping.
- **Integration:** one xv6 tree combining all three members' syscalls. Shared files: `syscall.h`, `syscall.c`, `sysproc.c`, `user.h`, `usys.pl`, plus `proc.h`, `proc.c`, `trap.c`, `Makefile`.
- **Skills:** `diagnosing-bugs`, `tdd`, `git-workflow-and-versioning`.

---

## Group feature G1: Cancel and Clean Kill (SPEC, mandatory)

- **Ahmad:** `setpgid(0, 0)` in child between `fork()` and `exec()`; `killpg(pgid, SIGTERM)`, 500 ms grace, `killpg(pgid, SIGKILL)`; reap children; inspect leftovers via `/proc`.
- **Haris:** cancelled runs never reach comparison; mark tests Cancelled; build process-tree test programs.
- **Sherbaz:** GUI cancel controls; Cancelled state in history; run experiment and graphs.
- **GUI states:** Terminating, Cleaned, number of processes reaped.
- **Also used for TLE termination.**
- **Experiment:** processes spawned 1 to 64, tree depth 1 to 8. Measure cleanup time (ms) and percentage of runs with zero leftover processes.
- **DECIDE:**
  - TLE within 1.2 s for a 1 s limit versus the 500 ms grace period. See DEC-07 for separate verdict and cleanup deadlines.
  - Cancel racing with normal completion. One authoritative state transition per submission.
  - Stale messages after cancel.
- **Known limit:** process groups are not containment. Descendants can call `setsid`/`setpgid`. Grandchildren are not reaped automatically. The PDF limits this mechanism to controlled academic cleanup. See [process management](../process-management.md).
- **EXTRA:** child subreaper, cgroup v2, isolation. Only as additions, never replacing the required demonstration.
- **Acceptance:** cancelling a forking, SIGTERM-ignoring program leaves no managed process. Workspace deletion waits for artifact release, and the session FIFOs remain available until coordinated shutdown. Repeated cancel is safe.
- **Skills:** `tdd`, `diagnosing-bugs`, `security-and-hardening`.

## Integration G2: service flow

Lifecycle: Contest receives submission, Runner prepares workspace and compiles, Checker gets compile result and requests each test, Runner executes with limits, Checker compares, Checker aggregates, Contest updates standings, GUI shows result.

FIFO messages (SPEC):

| Channel | Message |
|---|---|
| contest_to_runner | `SUB|id|lang|src_path|tl_ms|ml_kb` |
| runner_to_checker | `COMPILED|id|OK/CE|bin_path` and `RES|id|test|exit|ms|kb|out_path` |
| checker_to_runner | `RUN|id|test|in_path` |
| checker_to_contest | `VERDICT|id|AC/WA/TLE/MLE/RE/CE/IE|passed/total` |

Verdict rules: infrastructure failure is IE never WA; cancellation is not WA; killed-by-signal is not automatically TLE; failed allocation is not automatically MLE. Extra states: Cancelled, Interrupted, Late.
DECIDE: verdict precedence, state machine, early termination, duplicate verdicts must not double-count in scoring.

## Integration G3: graceful shutdown

Sherbaz's coordinator on SIGINT. Order: notify services, stop accepting work, finish or stop active work, terminate execution children, reap, stop threads, save state, remove FIFOs, exit. DECIDE order across services to avoid deadlock. Result: no leftover processes, no zombies, FIFOs removed, no fabricated verdicts. Ahmad's part: Runner stops cleanly and kills its children.

## Haris and Sherbaz module responsibilities

**Haris, Checker and Test Manager**
- M1: `sha-compare` helper per test via `fork`/`execl`/`waitpid`; report via pipe (e.g. `WA line=12`).
- M2: incoming `runner_to_checker.fifo`; outgoing to Runner and Contest.
- M3: `SIGUSR1` (GUI asks queue status, handler sets flag), `SIGINT`.
- M4: test dispatcher and detached comparator threads; shutdown waits for `active_cmp == 0`.
- M5: semaphore `pending_tests`; mutex over `results[]` and verdict aggregation.
- M6: FIFO vs LRU replacement on a test-data cache, slots 2 to 32, metrics hit ratio and "page faults" (really cache misses).
- M7: Problems and Tests panel.
- xv6: `getforkcount()`, test `forkcnttest` (3 forks succeed, 1 forced failure, result 3).

**Sherbaz, Contest and Scoreboard**
- M1: `sha-score` once per contest; restart if it dies, preserving or rebuilding state.
- M2: pipes to and from scorer; incoming `checker_to_contest.fifo`, outgoing `contest_to_runner.fifo`.
- M3: `SIGALRM` via `setitimer` every 1 s; flag only; intake thread enforces deadline; `SIGINT` saves standings outside the handler.
- M4: intake and standings threads; standings thread guard size 2 pages.
- M5: semaphore `board_pending`; mutex over `submissions[]` and `standings[]`.
- M6: Priority with Aging vs SJF; job length = tests x time limit; steady and end-burst workloads; average and max waiting time. This is a different scheduler from Ahmad's.
- M7: contest and scoreboard panel.
- Scoring: ICPC style, 20 minutes per wrong attempt. DECIDE which verdicts are penalized and whether penalty applies only to solved problems. Do not invent rules.
- xv6: `getrunnablecount()`, test `runqtest`.

## Acceptance tests (SPEC)

| Owner | Test | Expected |
|---|---|---|
| Ahmad | Valid C++ with custom input | Correct output, time and memory shown, child reaped |
| Ahmad | Infinite loop, 1 s limit | TLE within 1.2 s, no leftover process |
| Ahmad | xv6 `tickstest` | Ticks rise busy, not sleeping |
| Haris | Trailing spaces, ignore mode | AC; WA names first differing line |
| Haris | Runner killed mid-evaluation | IE not WA, error visible in GUI |
| Haris | xv6 `forkcnttest` | Count 3 |
| Sherbaz | AC and WA during contest | Correct solved count, 20 min penalties |
| Sherbaz | Submission 1 s after deadline | Late, standings unchanged |
| Sherbaz | xv6 `runqtest` | Counter matches synchronized scan |
| Group | Ctrl+C with executions and timers active | All exit, FIFOs removed, no zombies or orphans |
| Group | Checker killed mid-submission | GUI responsive, Interrupted, no invented verdict |

## Other open risks to decide

- Memory: `RLIMIT_AS` (virtual) is not peak RSS. `RLIMIT_NPROC` is per real user ID, not per submission.
- Workspace security: unique unpredictable paths, permissions, path validation under `/tmp/sharunner/`.
- Scheduling: application-level policy is not kernel CPU scheduling.

## Optional research

See [optional research](../research/README.md).

## Status

| Module | Status | Viva-ready |
|---|---|---|
| G0 | Runner baseline and proposed contracts available. Team approval pending. | partial |
| R1 to R4 | Runner implementation verified in WSL. Shared integration and rubric approvals pending. | Runner demo ready |
| R5 | Two Runner slots verified over real FIFOs in WSL. Integrated CT-13 pending. | Runner demo ready |
| R6 | Live experiment and graphs for review under DEC-09. | review pending |
| R7 | Run Code panel built and wired into the Qt shell. See the live Runner integration tests. | Runner demo ready |
| X1 | Implementation pending. | no |
| G1, G2, G3 | Group cancellation, judging and coordinated shutdown are implemented. See test evidence for verified scenarios. EXP-04 and remaining fault acceptance checks are open. | partial |
| RS | not started | no |

See the [test evidence](../testing.md) for the verified Runner scope.

## Open items

- Locate the three standalone responsibility files and reconcile them in place if they become available.
- Confirm what is due Saturday (code, demo, report, viva).
- Confirm Qt version and build tool with the team.
