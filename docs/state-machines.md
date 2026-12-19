# State machines

**Proposed pending shared review.** Each owner serializes its own transitions. A UI display event is not itself a state transition. Every terminal transition is idempotent.

| Owner and entity | Transitions | Invariants |
|---|---|---|
| Contest submission | Received → Late or Queued → Running → Judged / Cancelled / Interrupted | Admission uses current monotonic time and rejects at or after the contest deadline. A verdict may take Queued directly to Judged if progress is delayed. Contest serializes verdict, cancel and failure events. Late, Cancelled and Interrupted never enter the scorer |
| Checker evaluation | AwaitingCompile → Ready → AwaitingResult → Comparing → Ready or Finished | CE and IE can finish early. Each ordinal starts once. First non-AC test terminates the evaluation under the proposed fail-fast rule |
| Checker cancel | Any active state → Suppressed → Released | Suppression blocks new tests and comparisons. A comparator already dispatched can finish only to release its resources. Its result is discarded. STOPPED means all leases released |
| Runner execution | Queued → Starting → Running → Completed or Terminating → Cleaned / CleanupFailed | Running starts when the child is launched and recorded. Claim one outcome per execution. The timeout outcome can be known before cleanup. Group cleanup and resource collection each complete once |
| Scorer | Offline → Starting → Replaying → Ready → Offline | Contest owns history. Build a fresh scorer from committed, ordered verdicts after its prior instance is reaped |
| Service | Starting → Ready → Draining → Stopped, or Starting/Ready/Draining → Failed | GUI accepts each failure once. No automatic service restart in the MVP. The grader starts a fresh session after coordinated cleanup |

## Outcomes and scoring

| Evidence | Checker verdict |
|---|---|
| Every scheduled hidden test compares equal | AC |
| Exit 0 and legitimate mismatch | WA |
| Runner confirms a wall timeout or configured CPU limit trigger | TLE |
| Runner confirms its RSS policy threshold | MLE |
| Unexpected program signal or nonzero program exit | RE |
| Compiler or approved Python preparation reports a source error | CE |
| Transport, helper setup, comparison or platform failure | IE |

For a judged submission, whichever valid terminal event Contest commits first wins. A late cancel returns TOO_LATE. When accepted, the transition is irrevocable and subsequent verdicts are dropped. Checker suppresses work when it receives the cancel. Cross-process transit can leave pre-existing comparisons in flight. A user must never receive a verdict or score from those comparisons. See DEC-06 for approval of the intended race oracle.

Runner's dispatcher resolves local races. Before accepting a cancel or wall deadline for a running child, harvest already available child status. If no terminal status exists, commit the accepted stop reason once. A later signal or result cannot change it. If Contest already accepted a judged cancel, a locally completed execution still contributes only cleanup evidence. For custom Run Code the Runner is also the user-facing authority.

The proposed ICPC rule scores the first AC and adds 20 minutes per eligible wrong attempt for that problem before AC. It applies the penalty only when the problem is solved. Start with WA, TLE, MLE and RE as eligible; CE and IE remain visible outside penalty accounting. Verify the exact rubric under DEC-12. Checker failure produces Interrupted in Contest with no invented judged verdict. Runner failure produces one IE through a live Checker, with scoped IE fallback by Contest if notification delivery cannot complete and the submission is still active.

After either judging service fails, the shell disables submission. Contest marks pending submit commands Interrupted without staging their files. A scorer reply has a one-second deadline. Contest reaps a stalled helper and replays the committed history. Failed replay preserves the last complete standings.
