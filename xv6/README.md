# xv6: `getforkcount()`

Haris's xv6 system call (G11-XV6, AT-06). It is a patch against MIT
[xv6-riscv](https://github.com/mit-pdos/xv6-riscv), branch `riscv`, commit
`fa2ddcb7ca87a77af579380a6eafd5aff163b44f`. The xv6 tree itself is not stored here.

## Run it (Linux)

Needs `gcc-riscv64-linux-gnu`, `binutils-riscv64-linux-gnu` and `qemu-system-riscv`.

```sh
git clone https://github.com/mit-pdos/xv6-riscv.git
cd xv6-riscv
git checkout fa2ddcb7ca87a77af579380a6eafd5aff163b44f
git apply /path/to/sha-runner/xv6/getforkcount.patch
make qemu          # then type: forkcnttest   (Ctrl-A x quits)
```

`python3 xv6/run_test.py <xv6-riscv> <harts> [--usertests]` does the boot and checks unattended.

Tested with GCC 15.2.0 and QEMU 10.2.1 on Ubuntu 26.04 (WSL 2).

## How it works

`getforkcount()` returns the number of successful forks made by the calling process.

| File | Change |
|---|---|
| `kernel/proc.h` | `int nforks` in the fields private to a process |
| `kernel/proc.c` | `allocproc` sets it to 0; `kfork` adds 1 only after the child is runnable |
| `kernel/sysproc.c` | `sys_getforkcount` |
| `kernel/syscall.h`, `syscall.c`, `user/usys.pl`, `user/user.h` | registration |
| `user/forkcnttest.c`, `Makefile` | test program |

No lock: only the process itself reads or writes its count. `exec` keeps the count, since it is the
same process.

## What `forkcnttest` checks

- Three forks succeed and one is forced to fail (the parent first grows past half of memory, so the
  child's memory cannot be copied): the count is 3.
- A second failure path, a full process table, is not counted either.
- A child starts at 0, including one that reuses the slot of a process that had forked, and its own
  forks do not change the parent's count.

## Team agreement needed

`SYS_getforkcount` is **24**, leaving 23 for `getcputicks` and 25 for `getrunnablecount`. All three
members' changes go into one xv6 tree and touch the same files, so they must be merged by hand.
