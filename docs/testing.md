# Testing

Tests below are contracts for later implementation and evidence collection. All acceptance cases are planned. Use the [mocks](integration-contracts.md#independent-mocks) before real service integration and run the problem, timer, signal and process evidence on Linux.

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

Wire and expected-observation fixtures are in [contract-tests](contract-tests/README.md). All live service checks require adapters and implementations.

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
| Ahmad EXP-01 | FCFS vs RR over the two execution slots, 10–200 jobs, 10/50/100 ms quantum | Mean wait and turnaround in ms |
| Haris EXP-02 | FIFO vs LRU test-data cache, 2–32 entries and different expected-output access patterns | Hit ratio and misses (the page-fault analogue) |
| Sherbaz EXP-03 | Priority+Aging vs SJF, steady versus closing burst, estimated size = test count × time limit | Mean and max queue wait |
| Group EXP-04 | 1–64 spawned processes, depth 1–8, including controlled TERM-resistant programs | Cleanup latency and percent of runs with zero remaining members, plus actual reap count |

Use identical configured arrivals and durations for each policy in a comparison. Archive the workload definitions, configuration, results and graphs. Document seeds, machine, software revision and failed runs. The academic experiment methodology remains subject to DEC-09 and DEC-07.
