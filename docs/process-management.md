# Process and resource management

**Proposed contracts.** Preserve §3 M1–M5 and §5. The [decision register](decisions.md) records policy and approvals.

## Runner children and helpers

The dispatcher owns FIFO I/O and collects execution-helper statuses. Two workers share `run_slots`, a POSIX counting semaphore initialized to two. The job mutex guards the queue, active assignments, cancellation and helper wait requests. Workers release the mutex before executing a job or waiting for cleanup. A submission has one active request at a time. Compilation uses the same slots.

One 256 KiB monitor thread samples `/proc/<pid>` every 50 ms. It reads the program and all its descendants, up to 256 processes. Each slot has its own PID, sample, deadline and wake channel. The helper also enforces the elapsed-time deadline locally. A slot returns after the program tree and helper are reaped and the job has closed its output. SIGINT discards queued work, stops both active slots and joins the workers. The session owner retains the FIFO paths.

**ADR-002.** Use the existing SIGCHLD self-pipe with `SA_NOCLDSTOP`. The handler saves errno, attempts one nonblocking byte write and restores errno. A full pipe already supplies a wakeup. Keep endpoints ready until the handler is disabled. The dispatcher drains the pipe and loops over `wait4(-1, ..., WNOHANG, ...)`; positive PID yields one record, zero ends that drain, EINTR retries, and ECHILD ends the drain and is checked against the registry. With one dispatcher as spawner/reaper, register children before it next drains notifications. Use the same path during shutdown, including natural exits and signaled exits. Record exit/signal, user+system CPU and peak RSS with child identity once. Only the actual parent or qualifying adopter can wait on a child. Haris and Sherbaz retain their own `waitpid` duties for their own helper processes. [wait4(2)](https://man7.org/linux/man-pages/man2/wait4.2.html) · [getrusage(2)](https://man7.org/linux/man-pages/man2/getrusage.2.html)

M5 uses a separate execution helper for each active job. Each helper adopts and reaps its own descendants and reports the actual program's CPU and RSS. This keeps escaped descendants attributable when jobs overlap. The main dispatcher reaps the helpers. An abnormal helper exit stops admission, drains the other slot and lets the Runner reap any adopted leftovers before exiting. This topology needs review under DEC-10 and ADR-002. The existing FIFO wire layouts stay in effect.

## Process isolation (jail)

Each execution helper enters a user namespace and a PID namespace before it starts the program. The helper starts a small init process as PID 1 of the jail. Init also gets its own mount namespace. The init process starts the program as PID 2 and passes its exit status and resource use back to the helper. The program has normal signal behaviour.

- The program cannot see or signal the helper, the Runner or other jobs. Their PIDs do not exist in the jail.
- When init exits, the kernel kills every other process of the jail. A descendant that calls `setsid` or `setpgid` cannot outlive the job. A fork bomb ends with the deadline.
- The user namespace maps the user to itself. The program gets no capability and no new privilege.
- The mount namespace has a private `/proc` that shows only the jail. A small tmpfs hides the session directory. Only the own workspace `run/<id>` stays visible, at the same path. The program cannot read `tests/` or `stage/`, cannot open the session FIFOs and cannot see or change the workspace or output of another submission. `/tmp` stays shared, because the compiler needs it.
- The program does not inherit the environment of the Runner. It gets `PATH`, `HOME` (the workspace), `LANG=C.UTF-8` and `PYTHONDONTWRITEBYTECODE=1`.
- Each program and compiler gets `RLIMIT_FSIZE` of 16 MiB and `RLIMIT_CORE` of 0. A write past the file limit raises SIGXFSZ and the verdict is `SIG:25`. In Python the write fails with an exception.
- The Runner checks at start that a jail is available. The check includes the mount namespace and a private `/proc`. It prints a warning if not. It then uses the process-group and subreaper cleanup that the next section describes, and the isolation guarantees do not hold. Set `SHARUNNER_REQUIRE_JAIL=1` to make the Runner refuse to start without a jail.
- The monitor sums resident memory over the program and its descendants. It reads `task/*/children`, which needs `CONFIG_PROC_CHILDREN`. It reads at most 1024 processes per sample, and it reads each `children` file to its end. It opens one process directory at a time, so a large tree does not use the descriptors of the Runner.

Tests: `runner_isolation` runs the signal attacks and a fork bomb. The evidence is the CTest result and the fork-bomb time of about 2.5 s with no leftover process.

## Time and memory verdicts

| Verdict | Rule |
|---|---|
| TLE (compute) | The CPU time of the program and its descendants reaches the limit. The monitor checks every 50 ms, so TLE arrives 0–50 ms after the limit. A busy machine does not change it. |
| TLE (blocked) | The elapsed time reaches `wall_limit_ms(limit) = 2 × limit + 1000 ms`. This stops a program that sleeps or waits. With a 1 s limit that is 3 s. |
| MLE (sampled) | The memory of the program tree is above the limit at a sample. One process counts its resident size. A tree counts proportional size (PSS), so forked workers that share memory are not counted once per process. |
| MLE (denied) | The kernel refused a request of 1 MiB or more with ENOMEM, and the program then crashed or exited with a non-zero status. A program that handles the failure and exits 0 is not MLE. |
| IE | The Runner could not run or measure the job. |

The jail init process finds a denied request. It traces the program with `ptrace` and a `seccomp` filter on `mmap` and `mremap` for lengths of 1 MiB or more, in every process and thread of the program. Smaller requests are not traced and cost nothing. If `ptrace` or `seccomp` is not allowed, the check is off and a failed allocation shows as a runtime error. Only x86-64 and AArch64 are supported.

## Runner lifetime

The Runner stops by itself when its parent process ends. It watches the parent with a `pidfd`, so a parent thread that ends does not stop it. It then stops the jobs, cleans up and exits with status 0. A parent with PID 1 (a daemon) is not watched.

## Limits, deadlines and cleanup

Each helper confirms the program's process group at startup. It sends SIGTERM at expiry and SIGKILL after 500 ms if the direct child stays alive. It reaps the program, then scans for group members and adopted orphans, including descendants that changed sessions. A descendant that leaves both the group and adoption chain remains outside the cleanup guarantee. The helper reports confirmed reaping counts to the dispatcher. If it cannot verify cleanup, Runner stops taking new work. Early LIMIT reports preserve the distinction between verdict time and cleanup time.

The monitor also compares sampled resident memory with the limit. If it is over the limit, the program is terminated at once and the Runner reports MLE. A short peak between two 50 ms samples is still found afterwards by the peak from `wait4()`.

- Keep `RLIMIT_CPU` as a whole-second backstop. The sampled CPU time decides TLE. Use measured CPU time to distinguish a limit from an unrelated SIGXCPU. The compiler has a 10 s wall budget. A compile that a limit or a signal ends (time, memory, file size, crash) is CE, and the diagnostic ends with a line such as `Compile stopped: time limit`. The diagnostic is cut to 64 KiB. Only a failure to start the compiler or to make files is IE.
- Treat `RLIMIT_AS` as virtual address-space protection. Propose a separate headroom setting from the judging RSS threshold. Define MLE on credible monitored RSS evidence. Report observed peak RSS via the reaper. A failed allocation or arbitrary signal alone cannot identify MLE. Monitor sampling and accounting do not provide group-wide peak memory. Validate against the approved lab corpus and document missed transient peaks.
- The Runner ignores SIGXFSZ. A file limit that the launcher sets then gives EFBIG, and the job ends with IE. A judged program gets the default SIGXFSZ action back before `exec`.
- The Runner writes the compiler messages itself and keeps at most 64 KiB. It adds a line when it cuts them.
- If the launcher lowers the soft `RLIMIT_NOFILE` under the poll set of the Runner, `poll` gives EINVAL. The Runner then raises the soft limit to the hard limit and continues. A job that cannot get a descriptor ends with IE.
- Mark every inherited descriptor close-on-exec before `exec`. Use `close_range()` (Linux 5.11). If the kernel returns ENOSYS or EINVAL, set the flag with `fcntl` on each descriptor up to the soft limit, at most 65536.
- Apply `RLIMIT_NPROC` under an agreed unprivileged real UID. It limits that UID's extant tasks on Linux, with privilege exemptions and concurrent runs sharing the budget. Record the configured baseline and leave headroom for judge processes. It does not implement an exact per-submission descendant cap. [getrlimit(2)](https://man7.org/linux/man-pages/man2/getrlimit.2.html)

The threaded service launches the isolated helper with `posix_spawn()`. The single-threaded helper uses `fork()`, applies the child limits, and calls `execvp()`. [signal-safety(7)](https://man7.org/linux/man-pages/man7/signal-safety.7.html)
- Establish the dedicated process group before user code runs. Resolve cancellation during Starting through the dispatcher once the group identity is confirmed. Send TERM, give surviving members up to 500 ms, then send KILL if members remain. Verify managed group cleanup and reap direct children. A legitimately exited group can complete before the grace period. Record actual reaped count and observed remaining members separately. Observe controlled descendants via `/proc`; only wait-owned children contribute to reaped count.
- Publish custom TLE or a test TLE to Checker as soon as the timeout outcome is committed. If final metrics are unavailable, send a separate proposed `LIMIT` event as described below. Keep the UI in Terminating until cleanup completes. A termination-resistant loop can exceed 1.2 s to Cleaned after a 1 s wall limit. Instructor approval is required to separate verdict deadline from cleanup deadline.
- Process groups provide cleanup only for members that remain in the group. Delivery, process exit, parent reaping and verification are distinct. Even with successful cleanup, ordinary grandchildren generally have other parents and may be reaped by their parent or an adopter. Abrupt loss of Runner can also lose its orchestration of the group. The required fault tests must record these limits deliberately. [killpg(3)](https://man7.org/linux/man-pages/man3/killpg.3.html) · [child subreaper](https://man7.org/linux/man-pages/man2/PR_SET_CHILD_SUBREAPER.2const.html)

For a judged run, the proposed early `LIMIT|id|test|TLE/MLE` frame uses Runner → Checker, followed by final `RES` with collected metrics after reaping and output closure. Checker can publish the recorded limit verdict once on LIMIT, suppress further tests and await lease release. For a custom run GUI receives LIMIT on QProcess stdout. If cleanup fails, show FAILED independently and fail the active session. Approve the extra frame together with the timing oracle (DEC-07 and DEC-08).
