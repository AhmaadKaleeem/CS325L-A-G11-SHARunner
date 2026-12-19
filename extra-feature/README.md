# Extra feature: Cancel and Clean Kill

The user can cancel a queued or running submission. The Runner stops the whole process tree of the
submission, not only the first process. The GUI shows how many processes it cleaned up.

## How it works

1. The user selects a submission in the Contest tab and selects **Cancel selected**.
2. The GUI sends `CANCEL|id|request` to the Contest service. Contest answers `CANCEL_ACK` with ACCEPTED, TOO_LATE or UNKNOWN.
3. After ACCEPTED the GUI sends the same `CANCEL` to the Checker and the Runner.
4. The Runner sends SIGTERM to the process group of the submission. After a 500 ms grace period it sends SIGKILL.
5. The Runner reaps every child and sends `CLEANUP|id|test|CLEANED|reaped|remaining`.
6. The Checker stops scheduling and comparing the submission. A cancelled submission never scores.
7. The Contest tab shows the state `Cancelled` and the text `Cleaned (N reaped)`.

The message formats are in [the IPC protocol](../docs/ipc-protocol.md). The process rules are in
[process management](../docs/process-management.md).

## Where the code is

| Part | Owner | Files |
|---|---|---|
| Runner: group kill, escalation, reaping | Ahmad | `module1-242820/src/runner/execution_client.cpp`, `execution_host.cpp`, `job_pool.cpp`, `signals.cpp` |
| Checker: cancelled tests are not compared | Haris | `module2-242790/checker/src/service.c` |
| Contest: cancel request and state | Sherbaz | `module3-242835/contest/src/service.c` |
| GUI: cancel button and history column | Sherbaz | `module3-242835/src/gui/shell/contest_panel.cpp`, `contest_controller.cpp` |

## Tests

| Test (`ctest -R`) | What it proves |
|---|---|
| `runner_m5_cancel` | Cancel of queued and running jobs, repeated and unknown ids |
| `runner_m3m4_signals` | Group kill and escalation to SIGKILL |
| `proctree` | A program that forks a tree is cleaned up completely |
| `shell` | The Contest tab shows Cancelled and the cleaned count |
| `full_stack` | Cancel through the real GUI, Contest, Runner and Checker |

## Experiment

EXP-04 measures the cleanup time. See [exp04/README.md](exp04/README.md). A program that ignores SIGTERM is cleaned up in about 515 ms. A program that obeys SIGTERM is cleaned up in 13 to 20 ms.
