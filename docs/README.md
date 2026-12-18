# SHA Runner documentation

SHA Runner is a Linux desktop online judge. These pages describe what it is, how it is built and how it is verified. Documents marked *proposed* are agreed designs that still await sign-off from their owners. The [decision register](decisions.md) tracks each one.

## Product

| Page | Contents |
|---|---|
| [Overview](overview.md) | Who it is for, features, languages, verdicts, scoring and components |
| [Roadmap](roadmap.md) | Delivery gates, exit evidence and open blockers |

## Design

| Page | Contents |
|---|---|
| [Architecture](architecture.md) | Process topology, responsibilities and the four FIFOs |
| [IPC protocol](ipc-protocol.md) | Wire frames, framing rules and the GUI control channel |
| [State machines](state-machines.md) | Lifecycles, verdict mapping and cancellation races |
| [Process management](process-management.md) | Child reaping, limits, deadlines and cleanup |
| [Reliability](reliability.md) | Threat model, CAP view, maintainability and the quality gate |
| [Run Code panel](run-code-panel.md) | M7 layout, light and dark colours, states, text and Qt structure |
| [Integration contracts](integration-contracts.md) | Ownership, workspaces, startup, shutdown, failure and mocks |
| [Decisions](decisions.md) | Open and proposed design decisions with options and owners |

## Quality

| Page | Contents |
|---|---|
| [Testing](testing.md) | Contract cases, acceptance tests and measurement experiments |
| [Contract test vectors](contract-tests/README.md) | Machine-readable cases and the `verify.py` checker |
| [Engineering standards](standards.md) | Rules for process, signal, timing and review work |

## Reference and research

| Page | Contents |
|---|---|
| [Optional research](research/README.md) | Benchmarking and cleanup topics outside the main roadmap |
| [Academic project material](academic/README.md) | Course specification, requirement traceability, module scope and the xv6 exercise |
