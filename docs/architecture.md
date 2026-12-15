# System architecture

The Qt GUI supervises Runner, Checker and Contest with QProcess. It owns the main window and shows the three panels. Module-to-module judging uses the four named FIFOs. QProcess standard I/O carries GUI commands, updates and lifecycle notifications. Each module owns its helper pipe and its own child reaping.

```mermaid
flowchart TD
    accTitle: SHA Runner process topology
    accDescr: The GUI supervises three services. Four named FIFOs carry judging messages between services.
    GUI["Qt GUI"] <-->|QProcess| Runner["Compiler and Runner"]
    GUI <-->|QProcess| Checker["Checker and Test Manager"]
    GUI <-->|QProcess| Contest["Contest and Scoreboard"]
    Contest -->|contest_to_runner| Runner
    Runner -->|runner_to_checker| Checker
    Checker -->|checker_to_runner| Runner
    Checker -->|checker_to_contest| Contest
    Runner <-->|stdin and stdout pipes| Execution["Execution helper and program"]
    Checker <-->|comparison report pipe| Compare["sha-compare"]
    Contest <-->|verdict and score pipes| Score["sha-score"]
```

Contest admits submissions and owns the standings. Runner prepares sources and artifacts and reports per-execution facts. Checker owns test discovery and ordering, comparison and the judged verdict. Contest applies that verdict at most once, and GUI presents the authoritative state. A scorer restart rebuilds its state from Contest's accepted verdict history before publishing new standings.

The custom-input panel uses the direct GUI–Runner control path. Runner uses the same execution and cleanup machinery. Checker and Contest receive no custom-run records. The PDF depicts a separate execution helper and user programs. The proposed process ownership is in [process management](process-management.md), pending DEC-10.

See [integration contracts](integration-contracts.md) for start and stop ordering and [IPC](ipc-protocol.md) for directional endpoints. Run it with controlled test fixtures under the agreed unprivileged account.
