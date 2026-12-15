# Overview

SHA Runner is a single-machine Linux desktop judge. People use it to practise programming, to check code against hidden tests, and to run timed contests with a live scoreboard.

## Who it is for

| Role | What they do |
|---|---|
| Student or practitioner | Write C, C++ or Python, run it on custom input, or submit it for judging |
| Contest organiser | Define problems and hidden tests, set a deadline and watch the standings |

## Features

- **Editor and Run Code panel.** Edit a program, give it input and see output, CPU time and peak memory.
- **Hidden-test judging.** Each submission runs in its own workspace against a frozen test inventory. Output is compared with the expected answer. The comparison can ignore trailing spaces. A mismatch reports the first differing line.
- **Resource limits.** Per-run time and memory limits, plus a process-count guard.
- **Concurrent evaluation.** Two execution slots run submissions in parallel. Further submissions wait in a queue.
- **Live standings.** ICPC-style ranking that updates when verdicts arrive.
- **Cancel and Clean Kill.** Stop a queued or running submission. The whole process group receives SIGTERM. Anything still alive after 500 ms receives SIGKILL. The interface shows each stage of cleanup.
- **Safe shutdown.** Ctrl+C stops admission, drains every service and removes the FIFOs.

## Languages

C, C++ and Python. C and C++ sources are compiled first and a compiler error becomes a CE verdict. Python sources are prepared and run directly.

## Verdicts

| Verdict | Meaning |
|---|---|
| AC | Every hidden test produced the expected output |
| WA | The program exited normally and a test output differed |
| TLE | The program exceeded its time limit |
| MLE | The program exceeded its memory threshold |
| RE | The program crashed or exited with a nonzero status |
| CE | The source did not compile or prepare |
| IE | The judge itself failed. Never counted against the contestant |

Three further outcomes are separate from verdicts. **Late** means the submission arrived at or after the contest deadline. **Cancelled** means the user stopped it. **Interrupted** means a judge service died while the submission was active. None of them score.

## Scoring

Standings follow ICPC rules. Contestants rank by problems solved, then by total penalty. A solved problem adds the elapsed contest time plus 20 minutes for each earlier wrong attempt on that problem. WA, TLE, MLE and RE count as wrong attempts. CE and IE do not. The exact rubric and tie-breaking are proposals under [DEC-12](decisions.md).

## Components

The desktop app starts and watches three services. Each service owns its own helper process.

| Component | Executable | Helper | Owner |
|---|---|---|---|
| Desktop app | `sharunner-gui` | | Sherbaz |
| Compiler and Runner | `sharunner-runner` | execution helper | Ahmad |
| Checker and Test Manager | `sharunner-checker` | `sha-compare` | Haris |
| Contest and Scoreboard | `sharunner-contest` | `sha-score` | Sherbaz |

[Architecture](architecture.md) shows how they connect. [Integration contracts](integration-contracts.md) lists who is accountable for each shared interface.

## Scope

SHA Runner runs on one Linux host. It is not a web application, a cloud service or a distributed judge, and it supports no languages beyond C, C++ and Python.

## Status

The design is written and the [contract test vectors](contract-tests/README.md) exist. Application code has not started. See the [roadmap](roadmap.md) for the delivery gates and the [decision register](decisions.md) for what is still open.
