# Roadmap

The [integration ownership](integration-contracts.md) and [approval register](decisions.md) govern this proposed roadmap. Runner M1–M4 have [local WSL evidence](testing.md). Full service integration and delivery dates remain open. See [academic project material](academic/README.md) for the course calendar question.

| Gate | Ahmad | Haris | Sherbaz | Exit evidence |
|---|---|---|---|---|
| 0. Freeze contracts | Review child ownership, limits and cancellation | Ratify grammar, manifest, verdicts, mock adapter contract | Confirm actual checkout, GUI/control ordering, scoring and instructor questions | Agree IDs, artifact ownership, deadlines and rejection cases. Record toolchain and grading clarifications |
| 1. Independent vertical slices | One C++ custom execution against GUI mock, pipe I/O, measured direct child, one self-pipe reaper | Shared FIFO codec and one prepared test against a Runner mock, comparison helper, AC/WA and IE | Qt supervisor shell and Contest admission/scorer using Runner/Checker mocks, duplicate verdict protection | CT-01–CT-04 and each member records their local baseline. xv6 branch can start after revision and ABI agree |
| 2. First integrated judged submission | Compile C/C++ and prepare Python, publish artifacts, drive RUN/RES with two slots | Resolve manifest, issue sequence, compare and publish one verdict | Admit a contest submission, show the three panel states and scoreboard | Live custom run and hidden-test judged path. CT-03, CT-04, CT-11 and AT-01/04/07 pass |
| 3. Failure, limits and shutdown | Monitor, deadline and quota behavior, cancel/start race, group cleanup evidence | Suppress work on cancel, queue status, release leases, Runner fault IE | Cancel and failure presentation, timer, scorer replay, SIGINT coordinator | CT-05–CT-16 and remaining judge acceptance cases pass with approved oracles |
| 4. Evidence and handoff | EXP-01, AT-03 and group cancellation instrumentation | EXP-02, AT-06 and group test programs | EXP-03, AT-09 and group experiment capture and plots | EXP-04 plus all experiments, integrated xv6 boot, all 11 AT checks, reproducible demo |

The gates do not override the course requirements. Language support, M1–M7, experiments, xv6 and the group feature stay in the required scope. The [research directory](research/README.md) holds optional topics separately.

## Active blockers

- Ownership lives in [module scope](academic/module-scope.md). The three standalone responsibility files it once referenced are missing and need reconciling.
- Obtain team sign-off on all shared contracts and the instructor clarifications listed in the decision register. The course PDF shows no grading or schedule approval.
- Pin Qt, compiler, interpreter, Linux and xv6/QEMU versions. Agree manifests and helper protocol payloads and settle test/runner observation limits before freezing the live fixtures.
