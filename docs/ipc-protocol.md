# IPC protocol

**Status: proposed.** The base wire layouts and four directed FIFO names under `/tmp/sharunner/` come from §4 of the [course specification](academic/G11_Specification_Revised.pdf). In grammar cells, a slash separates alternative values unless the field is the literal ratio `passed/total`.

| FIFO | Producer → Consumer | Frames |
|---|---|---|
| `contest_to_runner.fifo` | Contest → Runner | `SUB\|id\|lang\|src_path\|tl_ms\|ml_kb` |
| `runner_to_checker.fifo` | Runner → Checker | `COMPILED\|id\|OK/CE/IE\|bin_path`, `RES\|id\|test\|exit\|ms\|kb\|out_path` |
| `checker_to_runner.fifo` | Checker → Runner | `RUN\|id\|test\|in_path` |
| `checker_to_contest.fifo` | Checker → Contest | `VERDICT\|id\|AC/WA/TLE/MLE/RE/CE/IE\|passed/total` |

Proposed additive Runner → Checker frame: `LIMIT|id|test|TLE/MLE`. The Runner sends it when it starts to terminate the program, before the final RES. It carries no usage metrics. TLE means the CPU time reached the limit, or the elapsed time reached `2 × limit + 1 s` for a program that sleeps. MLE means the memory passed the limit, or the kernel refused a large request and the program then failed. See [process management](process-management.md#time-and-memory-verdicts). The send is one non-blocking write. A full FIFO drops it, and RES still follows. `COMPILED|id|IE|-` reports an infrastructure failure of the compile step. The service keeps running. The Runner also sends it when the source file is missing, unreadable or not a regular file. A source that is a symlink or leaves its stage directory gets no reply. A RUN for a submission without a usable program (compile error, compile in progress or infrastructure error) gets `RES|id|test|IE|0|0|-`. A RUN whose input path is outside `tests/` gets the same IE reply. A repeated or conflicting SUB or RUN is dropped. The first request stays valid. A bad frame never stops the service for other submissions. When 256 jobs wait for a slot, the Runner stops reading the contest and checker FIFOs until the queue drains. The writers then wait in the FIFO.

Runner control on stdin and stdout (only when stdin is a pipe): `CANCEL|id|request` stops the running test of `id` with TERM, a 500 ms grace period and KILL, and the Runner sends no RES for it. Events are `CLEANUP|id|test|TERMINATING|0|0` then `CLEANUP|id|test|CLEANED/FAILED|reaped|remaining`. A cancel also stops a compile step of `id`, and the Runner sends no COMPILED for it. A cancel for a known submission that does not run sends `CLEANUP|id|0|CLEANED|0|0`. Later RUN frames for that `id` are dropped. A cancel for an unknown `id` sends `CANCEL_ACK|id|request|UNKNOWN`. A repeated cancel is silent.

## Fields and framing

- UTF-8, LF terminator, exact field counts, one write per complete frame including LF. Accept frames strictly below both 4096 bytes and the runtime `PIPE_BUF`. Reject embedded delimiter, LF, CR and NUL in fields. The controlled path alphabet avoids escaping in this revision.
- Use Linux `O_RDWR|O_NONBLOCK` pending ADR-001. Maintain one logical writer and reader per FIFO. Never read a service's outbound descriptor. A read can split or combine frames. Retain incomplete tails, bound the buffer, and discard an overlong frame through the next LF. EOF cannot establish peer death while a writer remains open.
- Queue bounded output in order. On `EAGAIN` retry the same frame when writable within its deadline. On `EINTR` without bytes written retry. Treat an unexpected short write as a broken channel and fail the session. Continuing with a suffix would violate atomic framing. Bound malformed input diagnostics and report protocol failures through the supervisor.
- `id` is a lowercase 32-hex token minted by Contest. GUI uses the same format for custom-run IDs in a disjoint logical namespace. Reject reuse within a session. `test` is a positive decimal test ordinal. `lang` is `c`, `cpp` or `python`. Limits are positive base-10 integers admitted against configured bounds. Numeric conversion is checked and units are milliseconds and KiB.
- `bin_path` is the prepared artifact for OK and `-` for CE. `ms` is captured CPU time and `kb` is reported peak RSS, never wall time or virtual size. `out_path` is a completed artifact or `-` when no output is available. `passed/total` counts successful comparisons and the full planned inventory, with `0/0` allowed before discovery (e.g. early CE or IE). Validate `0 ≤ passed ≤ total`.
- Proposed `exit` values within the existing field are `EXIT:n`, `SIG:n`, `TLE`, `MLE` or `IE`. `EXIT:0` is eligible for comparison. Nonzero exit and unexpected signals map to RE. Managed cancellation uses the control path. Reason and timing evidence belong to Runner.
- Checker issues one outstanding RUN per submission. There is one attempt per ordinal, no automatic retries. The execution identifier is the tuple `(session,id,test)`. A custom execution uses `test=0` only on control messages. Duplicate messages do not create new work or score events. The Runner drops conflicting duplicates and keeps the first request.
- Proposed ranges: a frame is at most 4095 bytes including LF. `EXIT:n` takes 0–255 and `SIG:n` takes 1–64. Integers are unsigned 32-bit.
- Proposed path alphabet: `A–Z a–z 0–9 . _ - /`, under `/tmp/sharunner/`, with no empty, `.` or `..` segment. `src_path` sits in `stage/<id>/`, `bin_path`, `out_path` and diagnostics in `run/<id>/`, and judged `in_path` in `tests/`. Custom-run source and input roots are not yet fixed.
- Pass artifacts by the allowed paths in [integration](integration-contracts.md). Keep source, test bytes and program output off FIFO messages. A partial record is invalid when its session ends.
- Use 1 to 64 letters, digits, dots, underscores or hyphens for a team name. Start a problem key without a dot.
- Put the selected problem key in the submission manifest. Checker loads new problem folders when it first resolves their keys.
- Keep optional solution guides in `solution.txt`. Checker leaves these files in the problem directory.

## GUI and QProcess control

This proposed interface uses LF-delimited frames on QProcess stdin (commands) and stdout (events), with the same delimiter and length validation. Use stderr for logs. GUI authoritatively associates each line with its child and current supervisor session. `session` and `request` are 32-hex tokens. The supervisor reports a dead child to the survivors.

| Direction | Message layout | Meaning |
|---|---|---|
| Service → GUI | `READY\|session`, `STOPPED\|session` | Session endpoints and workers available or shutdown completed |
| GUI → service | `SERVICE_DOWN\|session\|runner/checker/contest\|exit/start/timeout/protocol` | One peer failure per service generation |
| GUI → Contest | `START\|session` | Open admission once all services are ready |
| GUI → Contest | `SUBMIT\|team\|problem\|lang\|source_path` | Proposed (DEC-15). Submit a solution file for staging and judging |
| Contest → GUI | `SUB_STATUS\|id\|team\|problem\|lang\|state\|verdict\|passed/total` | Proposed (DEC-15). Report submission state and verdict to the history table |
| Contest → GUI | `SCORE_ROW\|rank\|team\|solved\|penalty\|last_ac_ms\|probs`, `SCORE_END\|count` | Proposed (DEC-15). Publish updated standings rows from `sha-score` |
| Contest → GUI | `CONTEST_TIME\|elapsed_ms\|duration_ms` | Proposed (DEC-15). Report contest clock progress on `SIGALRM` ticks |
| GUI → Contest | `DURATION\|session\|ms` | Set the contest length. Contest sends `CONTEST_TIME` at once. Resume admission when the length exceeds elapsed time |
| GUI → Contest | `CANCEL\|id\|request` | Request judged submission cancellation |
| GUI → Runner | `CANCEL\|id\|request`, `CUSTOM\|id\|lang\|src_path\|in_path\|tl_ms\|ml_kb` | Direct custom run control; relayed judged cancellation only after Contest accepts |
| GUI → Checker | `CANCEL\|id\|request` | Suppress future scheduling, comparison and verdicts |
| Service → GUI | `CANCEL_ACK\|id\|request\|ACCEPTED/TOO_LATE/UNKNOWN/STOPPED` | Contest or custom Runner makes the user-facing decision; STOPPED is Checker's completion of suppression and releases its artifact leases |
| Runner → GUI | `CLEANUP\|id\|test\|TERMINATING/CLEANED/FAILED\|reaped\|remaining` | Per-execution cleanup progress; counts direct or adopted children actually reaped and observed live group members. Queued cancellation uses test 0 with zero counts |
| Runner → GUI | `LIMIT\|id\|0\|TLE/MLE` | Early custom-run limit outcome; final metrics arrive separately |
| Runner → GUI | `CUSTOM_COMPILED\|id` | The compile worked. The program starts next |
| Runner → GUI | `CUSTOM_RESULT\|id\|exit\|ms\|kb\|out_path`, `CUSTOM_CE\|id\|diagnostics_path` | Custom completion or preparation diagnostics |
| Checker → GUI | `QUEUE_STATUS\|pending\|active` | Queue counts reported by dispatcher after SIGUSR1 |
| Checker → GUI | `RELEASE\|id` | Comparisons ended and Checker has closed Runner artifacts |
| Checker → GUI | `EVAL\|id\|problem\|total` | An evaluation exists. `problem` is `-` with total 0 when none was resolved (CE, unknown problem) |
| Checker → GUI | `TEST\|id\|test\|AC/WA/TLE/MLE/RE/IE\|line\|out_path` | One test decided, sent before `RELEASE`. `line` is the first differing line of a WA. For hidden tests `line` is 0 and `out_path` is `-` |
| Checker → GUI | `VERDICT\|id\|verdict\|passed/total` | Copy of the Contest verdict, sent after it and before `RELEASE` |
| GUI → Runner | `RELEASE\|id` | Relay after Checker RELEASE or STOPPED and GUI consumption, or after trusted Checker exit and GUI consumption |

On accepted judged cancellation GUI immediately relays to both Checker and Runner and tracks their independent acknowledgments and cleanup. The route never waits for a detached comparator before requesting OS termination. The terminal race rule lives in [state machines](state-machines.md). Remaining panel display payloads and scorer report encoding are open under DEC-15. No new FIFO is proposed.

## Custom run status

The Runner implements `CUSTOM` (Ahmad, M7). It checks that source and input paths are under `<root>/stage/<id>/`. It drops a repeated id. It sends `CUSTOM_RESULT|id|IE|0|0|-` for an unusable source. The output file is `<root>/run/<id>/output-0`. The Runner does not remove that directory. The GUI removes it after it reads the result. 

The Runner sends `CUSTOM_COMPILED|id` after a compile succeeds and before the program starts. The GUI shows Compiling until this frame arrives and Running after it. The frame comes once for each run. The Runner sends it after a successful compile only. It does not send it after `CUSTOM_CE` or `CUSTOM_RESULT|id|IE`. It does not send it when a cancel arrives during the compile. A late frame after a cancel is ignored by the GUI. Order: `CUSTOM_COMPILED`, then any `LIMIT`, then `CUSTOM_RESULT`.

### Output limit

A custom program can write 8 MiB (8,388,608 bytes) at most. When it writes more, the Runner stops it and keeps the first 8 MiB in the output file. The Runner then sends `CUSTOM_RESULT|id|OLE|ms|kb|out_path`. The result code `OLE` means output limit exceeded. A judged run (`RUN`, `RES`) does not change. A judged program that writes more than 8 MiB still gets `IE` and no output file.

Panel rules (proposed, DEC-16). The GUI must read Checker's stdout continuously, since a full pipe stops the Checker. It reads a sample's `out_path` while handling `TEST`, before relaying `RELEASE`; it follows no link and reads only a regular file. After Cancel no `EVAL`, `TEST` or `VERDICT` is queued for the id, but lines already queued may still arrive and the GUI ignores them. Hiding hidden tests is display policy, not isolation: a submitted program runs as the same user and can read the published tests and print them during a sample test, or overwrite a sample's output while a later test runs.
