# SHA Runner

A Linux desktop online judge for programming practice, automated code evaluation and competitive programming contests.

SHA Runner compiles and runs C, C++ and Python submissions under controlled limits, judges them against hidden test cases, and ranks contestants on a live scoreboard. It runs entirely on one machine. No server, account or network connection is needed.

> **Status: working Linux desktop integration under verification.** This checkout contains the Runner, Checker, Contest and Qt shell. See the [G11 traceability table](docs/academic/requirements-traceability.md) and [test evidence](docs/testing.md) for coverage and open acceptance checks.

## What it does

- **Practice mode.** Write code in the editor, supply your own input and see output, CPU time and peak memory.
- **Contest mode.** Submit against hidden test cases. Each submission gets its own isolated workspace, and results are compared with the expected output.
- **Clear verdicts.** AC, WA, TLE, MLE, RE and CE for the program, and IE when the judge itself fails. Late, Cancelled and Interrupted submissions are reported separately and never score.
- **Resource control.** The Runner measures CPU time and resident memory. An elapsed-time guard also stops sleeping or blocked programs. Linux's task limit applies to the user account. See [limit policy](docs/process-management.md) for measurements and known limits.
- **Concurrent judging.** Two execution slots run submissions in parallel while the rest queue.
- **Live scoreboard.** ICPC-style ranking by problems solved, then penalty time, updated as verdicts arrive.
- **Cancel and Clean Kill.** Stop a queued or running submission. The runner terminates the whole process group, escalates to a forced kill after a 500 ms grace period, and reports how many processes were cleaned up.

## How it works

A Qt desktop shell supervises three independent services. The services talk to each other over four named FIFOs under `/tmp/sharunner/`, and every message is one atomic text line.

```mermaid
flowchart LR
    GUI["Qt desktop app"]
    Contest["Contest and Scoreboard"]
    Runner["Compiler and Runner"]
    Checker["Checker and Test Manager"]
    GUI --- Contest
    GUI --- Runner
    GUI --- Checker
    Contest -->|submission| Runner
    Runner -->|result| Checker
    Checker -->|next test| Runner
    Checker -->|verdict| Contest
```

| Component | Executable | Responsibility |
|---|---|---|
| Desktop app | `sharunner-gui` | Editor, panels, service supervision, Cancel controls, coordinated shutdown |
| Compiler and Runner | `sharunner-runner` | Compile or prepare source, run it with limits, collect exit status, CPU time and peak memory |
| Checker and Test Manager | `sharunner-checker` | Order the tests, compare output through `sha-compare`, decide the verdict |
| Contest and Scoreboard | `sharunner-contest` | Admit submissions, enforce the contest deadline, rank participants through `sha-score` |

Read the full design in [architecture](docs/architecture.md).

## Requirements

- Linux with POSIX process, signal and FIFO support
- CMake 3.20+, a C11 and C++17 toolchain, and Python 3
- Qt 6 Widgets and Qt Test for the desktop application and its tests
- An unprivileged Linux user and a kernel that supports the Runner's Linux process and file APIs

From the repository root in Linux or WSL Ubuntu:

```sh
cmake -S . -B build
cmake --build build -j4
ctest --test-dir build --output-on-failure
./build/sharunner-gui ./module2-242790/checker/problems
```

Builds without Qt provide the command-line services. Stop any running judge session before running tests that use `/tmp/sharunner`. Use [the integration commands](docs/testing.md) to test only the service boundaries.

## Use the Contest tab

Select a problem and enter a team name. Choose C, C++ or Python. Paste a solution or open a source file, then select **Submit**.

Select **Contest Length** to set the number of minutes. Open **Code** to read and solve problems.
Select **Problems**, then **New Problem** to add a problem. See the [Contest tab guide](docs/contest-panel.md).

## Repository layout

One folder holds each module. Each folder has its own build file and tests.

| Folder | Content | Owner | Build target | Test names (`ctest -R`) |
|---|---|---|---|---|
| `app/` | Qt main window, service supervisor, shell and integration tests | all | `sharunner-gui` | `shell`, `runner_checker`, `full_stack` |
| `module1-242820/` | Member 1 (Ahmad Kaleem Bhatti): Compiler and Runner, Run Code panel | Ahmad | `sharunner-runner`, `sharunner-runcode` | `runner_`, `execute`, `prepare`, `signals`, `resource_monitor`, `runcode` |
| `module2-242790/` | Member 2 (Haris Mobeen): Checker, Test Manager and the shared IPC library | Haris | `sharunner-checker`, `sha-compare`, `sharunner_ipc` | `compare`, `engine`, `service`, `panel`, `codec`, `framer` |
| `module3-242835/` | Member 3 (Muhammad Sherbaz Zafar): Contest, Scoreboard and the Contest tab | Sherbaz | `sharunner-contest`, `sha-score` | `score`, `score_cli`, `contest_service`, `problem_set` |
| `extra-feature/` | Group feature: Cancel and Clean Kill | all | part of the targets above | see its README |
| `xv6/` | xv6-riscv source with the three system calls | all | `make qemu` | `python3 xv6/run_test.py xv6 3` |
| `patches/` | `member1.patch`, `member2.patch`, `member3.patch`, `combined.patch` | all | none | see "xv6 patches" |
| `graphs/` | Experiments EXP-01 to EXP-03: scripts, data and graphs | one per member | Python 3 scripts | `test_verify_results.py` in each folder |
| `report/` | Final report | all | none | none |
| `docs/` | Design and course documents | all | none | `docs/contract-tests/verify.py` |

## Build and run one module

Build one module with its target. Run its tests with `ctest -R`.

```sh
cmake -S . -B build
cmake --build build --target sharunner-runner -j4
ctest --test-dir build -R runner --output-on-failure
```

Replace `sharunner-runner` and `runner` with a target and a test name from the table.

The Qt app starts the three services and gives them a session token. Start the services with the app, not by hand:

```sh
./build/sharunner-gui ./module2-242790/checker/problems
```

The experiments need only Python 3 and the Runner. See the `README.md` in each `graphs/exp0N` folder for the exact command.

## xv6 patches

The xv6 target is [xv6-riscv](https://github.com/mit-pdos/xv6-riscv) at commit `fa2ddcb7ca87a77af579380a6eafd5aff163b44f`. `member1.patch`, `member2.patch` and `member3.patch` each add one system call and one test program. `combined.patch` holds all three. The `xv6/` folder holds the original source (commit `xv6: original source`) and the patched tree.

| Patch | System call | Test program | Status |
|---|---|---|---|
| `patches/member1.patch` | `getcputicks()` | `tickstest` | Present |
| `patches/member2.patch` | `getforkcount()` | `forkcnttest` | Present |
| `patches/member3.patch` | `getrunnablecount()` | `runqtest` | Present |
| `patches/combined.patch` | all three | all three | Present, tested on 1 to 3 harts |

See [xv6/README.md](xv6/README.md) for the apply and test steps.

## Documentation

| Read this | To learn |
|---|---|
| [Overview](docs/overview.md) | Product scope, verdicts, scoring and components |
| [Architecture](docs/architecture.md) | Process topology and responsibilities |
| [IPC protocol](docs/ipc-protocol.md) | FIFO and control-channel message formats |
| [State machines](docs/state-machines.md) | Lifecycles for submissions, evaluations and executions |
| [Process management](docs/process-management.md) | Limits, deadlines, reaping and cancellation |
| [Reliability](docs/reliability.md) | Threat model, CAP view, maintainability and the quality gate |
| [Integration contracts](docs/integration-contracts.md) | Ownership, workspace paths, startup and shutdown |
| [Testing](docs/testing.md) | Contract cases, acceptance tests and experiments |
| [Standards](docs/standards.md) | Engineering rules for contributors |
| [Roadmap](docs/roadmap.md) | Delivery gates and open blockers |
| [Decisions](docs/decisions.md) | Design decisions and their approval status |

The full index is in [docs/README.md](docs/README.md). Course material for the university project that produced SHA Runner is kept apart in [docs/academic](docs/academic/README.md).

## Contributing

Interfaces are shared between three modules, so a change to a message, state or path needs the owners of both sides to agree. Update the protocol, the contract tests and the decision record in the same change, and run the [contract checks](docs/testing.md) before integrating.

```text
python docs/contract-tests/verify.py --check-fixtures
```

Read [AGENTS.md](AGENTS.md) for ownership, review rules and the tooling used on this repository.

## License

Released under the [MIT License](LICENSE).
