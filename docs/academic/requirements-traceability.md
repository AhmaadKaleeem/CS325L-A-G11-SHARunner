# Requirements traceability

Requirement IDs identify academic coverage. See the linked test or experiment for the current evidence and integration status.

| Requirement | G11 source | Owner | Design / evidence |
|---|---|---|---|
| G11-CORE | §1 p. 1. Qt editor, custom input, hidden tests, verdicts, standings | All | [Specification](../overview.md), [architecture](../architecture.md), AT-01, AT-04, AT-07 |
| G11-LANG | §§1, 3 pp. 1–2. C, C++, Python, per-submission workspace | Ahmad | [Integration](../integration-contracts.md), AT-01 and supplementary language checks |
| G11-IPC | §§2, 4 pp. 1–2. Four named FIFOs and one-line atomic writes, paths only, helper pipes | All | [Protocol](../ipc-protocol.md), CT-01–CT-04, CT-11, ADR-001 |
| G11-A-M1 | §3 pp. 1–2. fork/execvp, CPU/AS/NPROC, wait4 and metrics | Ahmad | [Process management](../process-management.md), AT-01, AT-02, CT-13, ADR-002 |
| G11-A-M2 | §3 p. 2. stdin/stdout pipes and poll on incoming FIFOs | Ahmad | [Protocol](../ipc-protocol.md), [verified Runner IPC tests](../testing.md#runner-ipc-evidence-g11-a-m2), CT-01–CT-04 |
| G11-A-M3 | §3 p. 2. SIGCHLD SA_NOCLDSTOP, self-pipe and SIGINT stop | Ahmad | [Runner signal evidence](../testing.md#runner-signal-evidence-g11-a-m3), CT-10, CT-13, ADR-002 |
| G11-A-M4 | §3 p. 2. Dispatcher and monitor, 256 KiB stack, /proc every 50 ms, wall deadline | Ahmad | [Runner thread evidence](../testing.md#runner-thread-evidence-g11-a-m4), AT-02 |
| G11-A-M5 | §3 p. 2. Two run slots and queue/active mutex | Ahmad | [Runner slot evidence](../testing.md#runner-slot-evidence-g11-a-m5), CT-13 |
| G11-A-M6 | §3 p. 2. FCFS versus RR, workload and queue metrics | Ahmad | [EXP-01 live experiment](../../graphs/exp01/README.md), `verify_results.py` replay check, DEC-09 review pending |
| G11-A-M7 | §3 p. 2. Run Code panel, editor and metrics | Ahmad with Sherbaz | [Run Code panel design and built state](../run-code-panel.md), [custom run evidence](../testing.md#custom-runs-and-the-run-code-panel), `runner_custom`, `runcode`, `runcode_integration`, AT-01, AT-02 |
| G11-H-M1 | §3 p. 2. Per-test sha-compare fork/execl/waitpid, report pipe | Haris | [Architecture](../architecture.md), CT-03, CT-14, AT-04 |
| G11-H-M2 | §3 p. 2. RUN/RES and VERDICT directions | Haris | [Protocol](../ipc-protocol.md), CT-01–CT-04 |
| G11-H-M3 | §3 p. 2. SIGUSR1 queue status flag and SIGINT | Haris | [Protocol](../ipc-protocol.md), CT-10, CT-14 |
| G11-H-M4 | §3 p. 2. Dispatcher, detached comparator, wait for active_cmp == 0 | Haris | [Integration](../integration-contracts.md), CT-14 |
| G11-H-M5 | §3 p. 2. pending_tests semaphore and results/verdict mutex | Haris | [Scope](module-scope.md), CT-03, CT-14 |
| G11-H-M6 | §3 p. 2. FIFO vs LRU, cache slots and hit/miss metrics | Haris | EXP-02, DEC-09 |
| G11-H-M7 | §3 p. 2. Problems and Tests panel, expected/actual and diff | Haris with Sherbaz | AT-04, AT-05, DEC-16. `service` judges a problem published after Checker starts. `panel` reads the optional solution guide. |
| G11-S-M1 | §3 p. 2. One sha-score per contest, waitpid and restart | Sherbaz | [Architecture](../architecture.md), `module3-242835/contest/src/score.c`, `module3-242835/contest/src/sha_score.c`, `score`, `score_cli`, CT-12 |
| G11-S-M2 | §3 p. 2. Scorer request/reply pipes and Contest FIFO directions | Sherbaz | [Protocol](../ipc-protocol.md), `module3-242835/contest/src/service.c`, `contest_service`, CT-03, CT-12 |
| G11-S-M3 | §3 p. 2. SIGALRM setitimer 1 s, SIGINT and deadline | Sherbaz | [States](../state-machines.md), `module3-242835/contest/src/service.c`, `contest_service`, CT-10, CT-15, AT-08 |
| G11-S-M4 | §3 p. 2. Intake and standings threads, two-page guard | Sherbaz | [Scope](module-scope.md), `module3-242835/contest/src/service.c` (`pthread_attr_setguardsize`), TSan clean |
| G11-S-M5 | §3 p. 2. board_pending semaphore and submissions/standings mutex | Sherbaz | [Scope](module-scope.md), `module3-242835/contest/src/service.c`, `contest_service`, CT-03, CT-12 |
| G11-S-M6 | §3 p. 2. Priority+Aging vs SJF, burst and waiting metrics | Sherbaz | [EXP-03](../../graphs/exp03/README.md), `verify_results.py`, DEC-09 |
| G11-S-M7 | §3 p. 2. Timer, participants, history, solved/penalty/rank | Sherbaz | `shell`, `full_stack`, AT-07, AT-08, CT-12, `DURATION` in `contest_service` |
| G11-XV6 | §§3, 6 pp. 2–3. Three syscall names, kernel mechanisms, shared ABI | All | [xv6](xv6.md), AT-03, AT-06, AT-09 |
| G11-CANCEL | §§5–6 p. 3. Cancel queued/running, TERM→500 ms→KILL, UI and TLE path | All | [Process management](../process-management.md), CT-05–CT-07, CT-13, EXP-04, AT-02 |
| G11-IE | §§4, 6 pp. 2–3. IE on Runner failure and Interrupted on Checker death | All | ADR-001, CT-08, CT-09, AT-05, AT-11 |
| G11-SHUTDOWN | §§4, 6 pp. 2–3. SIGINT coordinator, all threads/children and FIFO cleanup | All | [Integration](../integration-contracts.md), CT-10, AT-10 |
| G11-DECL | §7 p. 3. Own work and instructor review fields | All | Signed declaration and formal instructor outcome are external to this design |

See [testing](../testing.md) for the complete case and experiment descriptions. [Decisions](../decisions.md) identifies the requirements that need team or instructor confirmation.
