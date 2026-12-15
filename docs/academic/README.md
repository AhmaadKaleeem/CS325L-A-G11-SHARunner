# Academic project material

SHA Runner began as project G11 in the Operating Systems Lab (CS-325L) at Air University Islamabad. This folder holds the course material. The product documentation in the parent folder does not depend on it, but every product requirement that the course assigns is traced here.

The [revised G11 specification](G11_Specification_Revised.pdf), dated 8 December 2026, governs all academic requirements. The copy in this repository has blank instructor approval fields, so no formal approval is assumed. Interpretations in the [decision register](../decisions.md) stay proposals until the team and, where noted, the instructor confirm them.

| File | Contents |
|---|---|
| [G11_Specification_Revised.pdf](G11_Specification_Revised.pdf) | The assignment as issued |
| [requirements-traceability.md](requirements-traceability.md) | Every requirement mapped to its design page and planned test |
| [module-scope.md](module-scope.md) | Per-member module breakdown, mechanisms M1–M7 and experiments |
| [xv6.md](xv6.md) | The three xv6-riscv system calls and their tests, separate from the Linux judge |

## Team

| Member | Module | Shared duty | xv6-riscv syscall |
|---|---|---|---|
| Ahmad Kaleem Bhatti | Compiler and Runner | Cancellation and clean termination, including TLE cleanup | `getcputicks(void)` |
| Muhammad Haris | Checker and Test Manager | FIFO format, IPC library, cancelling tests and process-tree fixtures | `getforkcount(void)` |
| Muhammad Sherbaz Zafar | Contest and Scoreboard | Qt main window, SIGINT coordinator, Cancel controls and experiment capture | `getrunnablecount(void)` |

## Deliverables

- Mechanisms M1–M7 for each member: processes, IPC, signals, threads, synchronization, a comparative experiment and the GUI panel.
- The group feature, Cancel and Clean Kill, with process-group termination, visible cleanup and a process-count and depth experiment.
- The three xv6 syscalls and their tests.
- The 11 acceptance cases in PDF §6, listed as AT-01 to AT-11 in [testing](../testing.md).

The due date and submission format are not confirmed by the PDF. An earlier planning note named Saturday 19 December 2026. Confirm it with the course calendar before treating it as a commitment. Optional topics that go beyond the course live in [research](../research/README.md) and stay outside the required roadmap.
