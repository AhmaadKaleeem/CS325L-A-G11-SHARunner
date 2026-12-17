# Checker and Test Manager

`sharunner-checker` judges submissions; `sha-compare` compares one test's output.
Covers G11-H-M1, M2, M4 and M5.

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
`trim` (default, ignores trailing spaces and trailing blank lines) or `exact`. The folder may hold
nothing else (hidden files aside). Only the first 16 MiB of a program's output is compared; longer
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

## Not built yet

`SIGUSR1` and `SIGINT` handling, `CANCEL`, the FIFO/LRU cache experiment and the Qt panel.
