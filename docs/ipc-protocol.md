# IPC protocol

**Status: proposed.** The base wire layouts and four directed FIFO names under `/tmp/sharunner/` come from §4 of the [course specification](academic/G11_Specification_Revised.pdf). In grammar cells, a slash separates alternative values unless the field is the literal ratio `passed/total`.

| FIFO | Producer → Consumer | Frames |
|---|---|---|
| `contest_to_runner.fifo` | Contest → Runner | `SUB\|id\|lang\|src_path\|tl_ms\|ml_kb` |
| `runner_to_checker.fifo` | Runner → Checker | `COMPILED\|id\|OK/CE\|bin_path`, `RES\|id\|test\|exit\|ms\|kb\|out_path` |
| `checker_to_runner.fifo` | Checker → Runner | `RUN\|id\|test\|in_path` |
| `checker_to_contest.fifo` | Checker → Contest | `VERDICT\|id\|AC/WA/TLE/MLE/RE/CE/IE\|passed/total` |

Proposed additive Runner → Checker frame: `LIMIT|id|test|TLE/MLE`. LIMIT may precede final RES and carries no usage metrics.

## Fields and framing

- UTF-8, LF terminator, exact field counts, one write per complete frame including LF. Accept frames strictly below both 4096 bytes and the runtime `PIPE_BUF`. Reject embedded delimiter, LF, CR and NUL in fields. The controlled path alphabet avoids escaping in this revision.
- Use Linux `O_RDWR|O_NONBLOCK` pending ADR-001. Maintain one logical writer and reader per FIFO. Never read a service's outbound descriptor. A read can split or combine frames. Retain incomplete tails, bound the buffer, and discard an overlong frame through the next LF. EOF cannot establish peer death while a writer remains open.
- Queue bounded output in order. On `EAGAIN` retry the same frame when writable within its deadline. On `EINTR` without bytes written retry. Treat an unexpected short write as a broken channel and fail the session. Continuing with a suffix would violate atomic framing. Bound malformed input diagnostics and report protocol failures through the supervisor.
- `id` is a lowercase 32-hex token minted by Contest. GUI uses the same format for custom-run IDs in a disjoint logical namespace. Reject reuse within a session. `test` is a positive decimal test ordinal. `lang` is `c`, `cpp` or `python`. Limits are positive base-10 integers admitted against configured bounds. Numeric conversion is checked and units are milliseconds and KiB.
- `bin_path` is the prepared artifact for OK and `-` for CE. `ms` is captured CPU time and `kb` is reported peak RSS, never wall time or virtual size. `out_path` is a completed artifact or `-` when no output is available. `passed/total` counts successful comparisons and the full planned inventory, with `0/0` allowed before discovery (e.g. early CE or IE). Validate `0 ≤ passed ≤ total`.
- Proposed `exit` values within the existing field are `EXIT:n`, `SIG:n`, `TLE`, `MLE` or `IE`. `EXIT:0` is eligible for comparison. Nonzero exit and unexpected signals map to RE. Managed cancellation uses the control path. Reason and timing evidence belong to Runner.
- Checker issues one outstanding RUN per submission. There is one attempt per ordinal, no automatic retries. The execution identifier is the tuple `(session,id,test)`. A custom execution uses `test=0` only on control messages. Duplicate messages do not create new work or score events. Conflicting duplicates fail or escalate the active submission.
- Proposed ranges: a frame is at most 4095 bytes including LF. `EXIT:n` takes 0–255 and `SIG:n` takes 1–64. Integers are unsigned 32-bit.
- Proposed path alphabet: `A–Z a–z 0–9 . _ - /`, under `/tmp/sharunner/`, with no empty, `.` or `..` segment. `src_path` sits in `stage/<id>/`, `bin_path`, `out_path` and diagnostics in `run/<id>/`, and judged `in_path` in `tests/`. Custom-run source and input roots are not yet fixed.
- Pass artifacts by the allowed paths in [integration](integration-contracts.md). Keep source, test bytes and program output off FIFO messages. A partial record is invalid when its session ends.

## GUI and QProcess control

This proposed interface uses LF-delimited frames on QProcess stdin (commands) and stdout (events), with the same delimiter and length validation. Use stderr for logs. GUI authoritatively associates each line with its child and current supervisor session. `session` and `request` are 32-hex tokens. The supervisor reports a dead child to the survivors.

| Direction | Message layout | Meaning |
|---|---|---|
| Service → GUI | `READY\|session`, `STOPPED\|session` | Session endpoints and workers available or shutdown completed |
| GUI → service | `SERVICE_DOWN\|session\|runner/checker/contest\|exit/start/timeout/protocol` | One peer failure per service generation |
| GUI → Contest | `START\|session` | Open admission once all services are ready |
| GUI → Contest | `CANCEL\|id\|request` | Request judged submission cancellation |
| GUI → Runner | `CANCEL\|id\|request`, `CUSTOM\|id\|lang\|src_path\|in_path\|tl_ms\|ml_kb` | Direct custom run control; relayed judged cancellation only after Contest accepts |
| GUI → Checker | `CANCEL\|id\|request` | Suppress future scheduling, comparison and verdicts |
| Service → GUI | `CANCEL_ACK\|id\|request\|ACCEPTED/TOO_LATE/UNKNOWN/STOPPED` | Contest or custom Runner makes the user-facing decision; STOPPED is Checker's completion of suppression and releases its artifact leases |
| Runner → GUI | `CLEANUP\|id\|test\|TERMINATING/CLEANED/FAILED\|reaped\|remaining` | Per-execution cleanup progress; counts direct or adopted children actually reaped and observed live group members. Queued cancellation uses test 0 with zero counts |
| Runner → GUI | `LIMIT\|id\|0\|TLE/MLE` | Early custom-run limit outcome; final metrics arrive separately |
| Runner → GUI | `CUSTOM_RESULT\|id\|exit\|ms\|kb\|out_path`, `CUSTOM_CE\|id\|diagnostics_path` | Custom completion or preparation diagnostics |
| Checker → GUI | `QUEUE_STATUS\|pending\|active` | Queue counts reported by dispatcher after SIGUSR1 |
| Checker → GUI | `RELEASE\|id` | Comparisons ended and Checker has closed Runner artifacts |
| Checker → GUI | `EVAL\|id\|problem\|total` | An evaluation exists. `problem` is `-` with total 0 when none was resolved (CE, unknown problem) |
| Checker → GUI | `TEST\|id\|test\|AC/WA/TLE/MLE/RE/IE\|line\|out_path` | One test decided, sent before `RELEASE`. `line` is the first differing line of a WA. For hidden tests `line` is 0 and `out_path` is `-` |
| Checker → GUI | `VERDICT\|id\|verdict\|passed/total` | Copy of the Contest verdict, sent after it and before `RELEASE` |
| GUI → Runner | `RELEASE\|id` | Relay after Checker RELEASE or STOPPED and GUI consumption, or after trusted Checker exit and GUI consumption |

On accepted judged cancellation GUI immediately relays to both Checker and Runner and tracks their independent acknowledgments and cleanup. The route never waits for a detached comparator before requesting OS termination. The terminal race rule lives in [state machines](state-machines.md). Remaining panel display payloads and scorer report encoding are open under DEC-15. No new FIFO is proposed.

Panel rules (proposed, DEC-16). The GUI must read Checker's stdout continuously, since a full pipe stops the Checker. It reads a sample's `out_path` while handling `TEST`, before relaying `RELEASE`; it follows no link and reads only a regular file. After Cancel no `EVAL`, `TEST` or `VERDICT` is queued for the id, but lines already queued may still arrive and the GUI ignores them. Hiding hidden tests is display policy, not isolation: a submitted program runs as the same user and can read the published tests and print them during a sample test, or overwrite a sample's output while a later test runs.
