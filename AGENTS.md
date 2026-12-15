# SHA Runner contributor instructions

This workspace is for project G11, SHA Runner: Online Judge. The [revised academic specification](docs/academic/G11_Specification_Revised.pdf) dated 8 December 2026 is authoritative. Use the [requirements traceability](docs/academic/requirements-traceability.md) and [decision register](docs/decisions.md) for interpretation and approval status.

- Ahmad owns Compiler and Runner, Haris owns Checker and the shared IPC library, and Sherbaz owns Contest, Scoreboard, the Qt shell and coordinated shutdown. The [shared contract](docs/integration-contracts.md) names producers, consumers and reviewers.
- Preserve all assigned M1–M7 mechanisms, three experiments, the group cancellation feature, the xv6 deliverable and acceptance checks. Keep [optional research](docs/research/README.md) outside the required roadmap.
- Treat wire examples, state names and mock fixtures as proposals until the affected owners agree and any required instructor clarification is recorded. Update the protocol, tests and traceability together when changing a shared interface.
- Run [contract checks](docs/testing.md) and the relevant academic acceptance checks before integration. Record evidence against requirement IDs.
- Query `graphify-out/graph.json` before architecture work and refresh it after significant changes. Keep installed agent skill bundles outside the graph corpus.


## Installed skills

- At session start, load `caveman:caveman` for replies and `andrej-karpathy-skills:karpathy-guidelines` for work that touches code.
- When the user names a skill, invoke the installed skill before starting the requested work. Load its `SKILL.md` through the host skill tool when available, or read it from the installed location. If a relevant skill is unavailable, report that and continue within the task scope.
- Use `graphify` for project and codebase questions. Build the local graph if it is missing, query it before broad inspection, and refresh it after significant changes. On `/graphify`, load the installed Graphify instructions first.
- Use `ponytail:ponytail` when writing or fixing code. Invoke the relevant Matt Pocock skill for debugging, TDD, reviews, architecture, domain modeling, prototyping, research, plan review, PRs, or agent instructions.
- For Qt interface or visual design work, load `impeccable` and `taste-skill:design-taste-frontend`. Apply guidance that fits the Qt desktop interface.
- Use `caveman:caveman-commit` for commit messages. Review staged files and run the relevant checks before committing.
