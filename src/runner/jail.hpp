#pragma once

#include <string>

// Process isolation for judged programs.
//
// A jail is a new user namespace, a new PID namespace and a private mount namespace. Programs started after
// enter_jail() see only their own processes, so they cannot signal the Runner, the
// execution helper or other jobs. The first program is PID 1 of the jail. When it
// exits, the kernel kills every other process of the jail. This holds for fork bombs,
// setsid() escapees and double forks. No sweep of /proc is needed.
//
// The mount namespace gives the jail its own /proc. A program then sees no host process. It also
// hides the session directory, so a program cannot reach tests/, stage/, the FIFOs or the
// workspace of another submission. Only the own workspace stays visible, at the same path.
//
// Call enter_jail() in a single-threaded process that runs one job. It changes only
// the processes that this process starts later.

// Enter a new user and PID namespace. The user id stays the same. Returns false if the
// kernel refuses, for example if unprivileged user namespaces are disabled.
bool enter_jail();

// Paths for the private session view. All strings come from the parent, so the child needs no
// memory allocation.
struct JailPaths {
    std::string root;        // session directory; a small private tmpfs hides it
    std::string run;         // <root>/run
    std::string own;         // <root>/run/<id>: the one workspace that stays visible
};

// Call in the first process of the new PID namespace, before it starts the program. Gives the
// process its own mount namespace, mounts a private /proc and, if paths is not null, hides the
// session directory except the own workspace. Calls only async-signal-safe functions.
bool setup_jail_mounts(const JailPaths* paths);

// True if a jail can be made here, with the mounts above. Runs the set-up in short-lived children.
bool jail_available();
