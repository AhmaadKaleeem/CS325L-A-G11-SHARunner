# Shared IPC library

Frame codec, line framer, bounded send queue and FIFO endpoints for all SHA Runner processes.
Interface: [`include/sharunner/ipc.h`](include/sharunner/ipc.h). Wire rules (proposed):
[`docs/ipc-protocol.md`](../../docs/ipc-protocol.md). C11, usable from C++.

## Build and test (Linux)

```sh
cmake -S ipc -B build/ipc -DIPC_SANITIZE=ON
cmake --build build/ipc
ctest --test-dir build/ipc --output-on-failure
```

Tested with GCC 15.2, CMake 4.2 and Python 3.14 on Ubuntu 26.04 (WSL 2). Version pinning is open (DEC-15).

## Using it

- Read: `ipc_fifo_open`, `poll` for `POLLIN`, `ipc_read`; call `ipc_parse` with the link's channel in the callback.
- Write: `ipc_format`, `ipc_writer_push`, then `ipc_writer_flush`. On `IPC_ERR_AGAIN` poll for `POLLOUT` with
  `ipc_writer_timeout_ms` as the timeout, and flush again on either event.
- `TIMEOUT` and `BROKEN` are final for a writer; report the failure to the supervisor.
- A writer and a framer each have one owner thread. `ipc_writer` is about 64 KiB: do not put it on a small stack.
- `ipc_write` switches the fd to non-blocking, including an inherited stdout.
- Ignore `SIGPIPE` in any process that writes to a plain pipe.
- A FIFO never reports peer death (ADR-001). The library does not check message order or duplicates.
