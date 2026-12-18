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
./build/sharunner-gui ./checker/problems
```

Builds without Qt provide the command-line services. Stop any running judge session before running tests that use `/tmp/sharunner`. Use [the integration commands](docs/testing.md) to test only the service boundaries.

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
