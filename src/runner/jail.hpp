#pragma once

// Process isolation for judged programs.
//
// A jail is a new user namespace and a new PID namespace. Programs started after
// enter_jail() see only their own processes, so they cannot signal the Runner, the
// execution helper or other jobs. The first program is PID 1 of the jail. When it
// exits, the kernel kills every other process of the jail. This holds for fork bombs,
// setsid() escapees and double forks. No sweep of /proc is needed.
//
// Call enter_jail() in a single-threaded process that runs one job. It changes only
// the processes that this process starts later.

// Enter a new user and PID namespace. The user id stays the same. Returns false if the
// kernel refuses, for example if unprivileged user namespaces are disabled.
bool enter_jail();

// True if a jail can be made here. Runs enter_jail() in a short-lived child process.
bool jail_available();
