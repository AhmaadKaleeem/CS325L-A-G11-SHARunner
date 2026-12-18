# Checker and Test Manager

`sharunner-checker` judges submissions; `sha-compare` compares one test's output.
Covers G11-H-M1 to M5 and the Checker's part of Cancel and Clean Kill.

## Build and test (Linux)

```sh
cmake -S checker -B build/checker
cmake --build build/checker
ctest --test-dir build/checker --output-on-failure
```

Add `-DSHARUNNER_SANITIZE=thread` or `address,undefined` for the sanitizer builds.
The `service` test uses `/tmp/sharunner/` and refuses to run while that directory exists.

## Run

```sh
sharunner-checker <session> <problems-dir> <path-to-sha-compare>
```

The GUI creates `/tmp/sharunner/` and its FIFOs first. Commands arrive on stdin, events leave on
stdout, diagnostics on stderr. Closing stdin stops the service after running comparisons end.

A problem is `<problems-dir>/<key>/` with `1.in`, `1.out`, `2.in`, ... and an optional `mode` file:
`trim` (default, ignores trailing spaces and trailing blank lines) or `exact`, an optional
`statement.txt`, and an optional `samples` file holding how many leading tests the user may see
(default 0). The folder may hold nothing else (hidden files aside). Only the first 16 MiB of a program's output is compared; longer
output is never accepted. Problems are copied
read-only to `/tmp/sharunner/tests/` at startup. A submission names its problem in
`/tmp/sharunner/stage/<id>/manifest`.

## Threads and synchronisation

| Part | Role |
|---|---|
| IO thread (`main`) | All FIFO and GUI traffic |
| Dispatcher thread | Waits on the `pending_tests` semaphore, one post per queued comparison |
| Comparator threads | Detached; each forks, execs `sha-compare`, reads its pipe and waits for it |
| Mutex | Guards results and verdicts (`engine.c`), `active_cmp` and the stop flag |

Shutdown waits until `active_cmp == 0` before `STOPPED`.

## Signals and Cancel

- `SIGUSR1`: the handler sets a flag and posts the semaphore; the dispatcher takes the counts and the
  GUI receives `QUEUE_STATUS|pending|active`.
- `SIGINT`: same path, then no new tests or comparisons, wait for `active_cmp == 0`, `STOPPED`, exit.
  Comparison children ignore `SIGINT`, so a Ctrl+C to the process group cannot turn one into a false IE.
- `CANCEL|id|request` on stdin: no further `RUN` or `VERDICT` for the id, then
  `CANCEL_ACK|id|request|STOPPED` once no comparison holds it. A `VERDICT` already queued for
  Contest before the `CANCEL` arrived may still be delivered; Contest drops it (state machines).

`fixtures/proctree <processes> <depth> [ignore-term]` builds a controlled process tree for the Cancel
checks; without arguments it reads the same words from stdin.

## Not built yet

The Qt panel. The cache experiment is in [experiment/](experiment/README.md).
