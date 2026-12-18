"""The process-tree fixture used to exercise Cancel and Clean Kill.

Usage: test_proctree.py <proctree binary>
"""

import os
import signal
import subprocess
import sys
import time
from pathlib import Path

binary = sys.argv[1]
failures = 0


def check(what, got, want):
    global failures
    if got != want:
        failures += 1
        print(f"FAIL {what}: got {got!r}, want {want!r}")


def members(group):
    """pid -> parent pid for every process of the group that is still running."""
    found = {}
    for entry in Path("/proc").iterdir():
        if not entry.name.isdigit():
            continue
        try:
            fields = (entry / "stat").read_text().rsplit(")", 1)[1].split()
        except OSError:
            continue
        if fields[0] != "Z" and int(fields[2]) == group:
            found[int(entry.name)] = int(fields[1])
    return found


def depth(tree, root):
    def level(pid):
        return 1 if pid == root else 1 + level(tree[pid])

    return max(level(pid) for pid in tree)


def wait_gone(group):
    end = time.monotonic() + 5
    while members(group) and time.monotonic() < end:
        time.sleep(0.01)
    return len(members(group))


for count, deep, ignore in [(1, 1, False), (2, 2, False), (10, 3, False), (64, 8, True), (5, 8, True), (64, 2, False)]:
    args = [binary, str(count), str(deep)] + (["ignore-term"] if ignore else [])
    proc = subprocess.Popen(args, stdout=subprocess.PIPE, start_new_session=True)
    try:
        ready = b""
        while len(ready) < count and (chunk := os.read(proc.stdout.fileno(), count - len(ready))):
            ready += chunk
        name = f"{count}/{deep}"
        check(f"{name} ready", ready, b"." * count)
        tree = members(proc.pid)
        check(f"{name} processes", len(tree), count)
        check(f"{name} depth", depth(tree, proc.pid), min(deep, count))
        os.killpg(proc.pid, signal.SIGTERM)
        if ignore:
            time.sleep(0.1)
            check(f"{name} survives SIGTERM", len(members(proc.pid)), count)
        else:
            proc.wait(timeout=5)
            check(f"{name} ends on SIGTERM", wait_gone(proc.pid), 0)
    finally:
        try:
            os.killpg(proc.pid, signal.SIGKILL)
        except ProcessLookupError:
            pass
        proc.wait(timeout=5)
    check(f"{count}/{deep} group gone", wait_gone(proc.pid), 0)

proc = subprocess.Popen([binary], stdin=subprocess.PIPE, stdout=subprocess.PIPE, start_new_session=True)
proc.stdin.write(b"6 3 ignore-term\n")
proc.stdin.close()
ready = b""
while len(ready) < 6 and (chunk := os.read(proc.stdout.fileno(), 6 - len(ready))):
    ready += chunk
check("arguments on stdin", (ready, len(members(proc.pid))), (b"." * 6, 6))
os.killpg(proc.pid, signal.SIGKILL)
proc.wait(timeout=5)

for bad in [[], ["0", "1"], ["65", "8"], ["4", "9"], ["4", "1"], ["4", "3", "nope"], ["4x", "3"]]:
    check(f"refuses {bad}", subprocess.run([binary, *bad], capture_output=True, timeout=5, input=b"").returncode, 2)

raise SystemExit(1 if failures else 0)
