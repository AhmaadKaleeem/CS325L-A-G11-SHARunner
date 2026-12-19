# Integration contracts

**Proposed pending team sign-off.** This file sets ownership before the [roadmap](roadmap.md). The [protocol](ipc-protocol.md) sets wire syntax and [state machines](state-machines.md) sets allowed transitions.

| Contract | Accountable owner | Joint reviewers and boundary |
|---|---|---|
| Frames, parsing, endpoint adapters | Haris | Ahmad and Sherbaz approve field meanings, endpoints, deadlines and compatibility |
| Submission IDs | Sherbaz | Contest mints judged IDs and GUI mints custom IDs. Ahmad and Haris preserve identity unchanged |
| Execution IDs | Haris and Ahmad | Checker chooses test ordinal. Runner registers one execution per session/ID/ordinal. Sherbaz preserves IDs for UI and scoring |
| Transitions | Sherbaz for submission, Haris for evaluation, Ahmad for execution | All approve cross-service ordering and idempotence |
| Verdicts | Haris for judging, Ahmad for execution facts, Sherbaz for scoring | No module invents another owner's outcome |
| Workspace | Ahmad for run tree, Haris for fixture tree, Sherbaz for session root and staging | Consumers receive read-only artifact leases, validate identity, and signal release |
| Cancellation | Sherbaz gates judged requests, Ahmad stops execution, Haris suppresses judging | All approve cancellation races, acknowledgments and cleanup evidence |
| Failure, startup and shutdown | Sherbaz | Ahmad and Haris own local readiness, drain and final reports |

## Paths and leases

GUI owns one session under the required `/tmp/sharunner/` root. An app-owned directory with restrictive permissions and verified exclusive session ownership avoids inherited stale FIFO state. Refuse an existing root with unexpected owner, type or active application. Create FIFO files once, and remove them only after service exit. Each module closes its own descriptors. Proposal preserves exact FIFO paths.

- Contest stages immutable validated copies at `/tmp/sharunner/stage/<id>/`. Release the source after Runner confirms preparation and has closed it. Keep the manifest until Checker releases the submission lease or exits. Haris owns published input and expected output under `/tmp/sharunner/tests/`. Checker passes input by path and keeps expected outputs on its side. The approved test inventory is frozen for the submission. Define how selected problem and inventory reach Checker under DEC-11. The proposal is a UTF-8 file at `stage/<id>/manifest` containing one LF-terminated controlled problem key such as `sum-01`. Checker resolves that key against the frozen inventory on COMPILED. Keep participant and contest identity in Contest. Runner can prepare C/C++ binaries or validated Python source as artifacts and retains its launcher choice locally. No source or test bytes travel over FIFOs.
- Runner owns `/tmp/sharunner/run/<id>/`. Use fixed safe artifact basenames within that tree, one output per execution and immutable outputs once reported. GUI owns custom staging and uses the same release contract. Validate ownership, resolved roots, field syntax and the opened file type. Reject traversal, unexpected symlinks and replacement of published artifacts.
- Workspace deletion requires terminal execution cleanup plus both consumer lease release and final GUI consumption. Checker sends RELEASE after normal processing and all comparator activity. STOPPED releases its leases during accepted cancellation. The supervisor can release a dead service's leases after confirming its exit. Persist only evidence agreed for the demo and remove temporary payloads when the lease ends.

## Startup, shutdown and failure

The Qt supervisor claims a fresh session directory with an exclusive `mkdir`. A second launch must leave an existing directory intact. Contest saves the final standings after both worker threads join. Qt passes a session-specific file in its application data directory, so FIFO cleanup does not remove the saved standings.

1. GUI claims the session, creates FIFOs, launches each service with the same session token in its startup arguments and waits for READY from all three. Contest opens admission only after GUI confirms readiness. Use `START|session` from GUI to Contest. A startup deadline turns failure into coordinated cleanup.
2. On Ctrl+C, GUI switches admission off and sends SIGINT to the three services. Signals set flags. Keep IPC and GUI event processing active through shutdown. Contest freezes admissions and saves committed standings. Checker stops dispatch, resolves cancellation, and waits for `active_cmp == 0`. Runner stops accepting work, cancels queued/running executions, drains the reaper, and joins its monitor. Contest also reaps scorer and joins both threads.
3. A service sends STOPPED when its own cleanup completes and then exits. GUI waits asynchronously for all exits before unlinking the four FIFOs and releasing the session. Use a bounded escalation policy under DEC-14. A forced stop records incomplete cleanup and retains evidence. Scorer replacement is internal to Contest.
4. GUI detects crashes through QProcess `finished` or fatal `errorOccurred` and relays SERVICE_DOWN. Ignore duplicate reports for the same session and service. Runner death stops new work and lets Checker emit IE for each affected active ID; Contest allows bounded time for those verdicts before committing a scoped IE fallback. Checker death makes affected active submissions Interrupted and asks Runner to stop their executions. Contest death stops scoring and causes the GUI to show Interrupted for outstanding judged work while it directs surviving services to stop that work. Service failure does not manufacture WA or recovery scores. If Checker commands are lost, GUI directs Runner to cancel affected IDs. All late data is filtered against terminal state.

## Independent mocks

Each mock exposes the same boundary as the corresponding service. [Contract cases](testing.md) name observable input/output and ordering.

| Mock | Accepts | Emits and controls |
|---|---|---|
| Stub Runner | SUB, RUN, CUSTOM, CANCEL, RELEASE and supervisor events | COMPILED, RES, LIMIT, CUSTOM_RESULT/CUSTOM_CE, CLEANUP; inject delayed result, compile rejection, confirmation and process exit |
| Stub Checker | COMPILED, RES, LIMIT, CANCEL, supervisor events and SIGUSR1 | RUN, VERDICT, QUEUE_STATUS, RELEASE and CANCEL_ACK; inject delayed comparison and fault |
| Stub Contest | START, VERDICT, CANCEL, deadline and supervisor events | SUB, CANCEL_ACK, one scoring effect or immutable terminal history |
| Stub GUI/supervisor | READY, STOPPED, CANCEL_ACK, RELEASE, CLEANUP and process exit | START, CANCEL relays, RELEASE relays, SERVICE_DOWN and SIGINT |
| Helper fakes | Program stdin, comparator paths/mode, or scorer replay events | Bounded stdout/stderr, comparison result/diff or scoreboard rows. Can exit or delay under script control |

The harness controls progression using events and a fake clock for deterministic tests. Reserve real signals and timers for the Linux acceptance tier. Exact helper and UI status payload approvals are tracked in DEC-15.

## Contest length

Send `DURATION|session|ms` to Contest. Use a positive length in milliseconds.
Contest sends `CONTEST_TIME` with the elapsed time and new length as soon as it accepts the update.
Admission resumes if the new length exceeds elapsed time. Keep existing submission times and standings.

## Add problems during a contest

Write the statement, sample count and test pairs to a dot-prefixed folder under the problems directory.
Rename the complete folder to its final problem key. Reject duplicate keys.
Checker publishes an unseen key when it resolves the submission manifest after compilation.
Keep previously published tests fixed for the session.
Use an optional `solution.txt` for the GUI solution guide. Checker publishes only test input and output files.
