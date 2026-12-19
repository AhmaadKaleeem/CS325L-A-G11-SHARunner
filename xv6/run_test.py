"""Boot xv6 in QEMU, run shell commands, check each for its success line.

Usage: run_test.py <xv6 tree> <cpus> [--usertests]
"""
import os
import select
import signal
import subprocess
import sys
import time


def main():
    tree, cpus = sys.argv[1], sys.argv[2]
    steps = [("tickstest", "tickstest: OK", 120), ("forkcnttest", "forkcnttest: OK", 120),
             ("runqtest", "runqtest: OK", 120)]
    if "--usertests" in sys.argv:
        steps.append(("usertests -q", "ALL TESTS PASSED", 900))
    subprocess.run(["make", "-s", "-C", tree, "kernel/kernel", "fs.img"], check=True)
    qemu = subprocess.Popen(["make", "-s", "-C", tree, "qemu", f"CPUS={cpus}"], start_new_session=True,
                            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    seen = b""

    def until(wanted, seconds):
        nonlocal seen
        end = time.monotonic() + seconds
        while wanted not in seen:
            if b"FAIL" in seen or b"panic" in seen or time.monotonic() > end:
                return False
            if select.select([qemu.stdout], [], [], 1)[0]:
                data = os.read(qemu.stdout.fileno(), 4096)
                if not data:
                    return False
                sys.stdout.buffer.write(data)
                sys.stdout.flush()
                seen += data
        return True

    ok = True
    try:
        for command, success, seconds in steps:
            if not until(b"$ ", 60):
                ok = False
                break
            seen = b""
            qemu.stdin.write(command.encode() + b"\n")
            qemu.stdin.flush()
            if not until(success.encode(), seconds):
                ok = False
                break
    finally:
        os.killpg(qemu.pid, signal.SIGKILL)
        qemu.wait()
    print(f"\n== {'PASS' if ok else 'FAIL'} with {cpus} hart(s)")
    return 0 if ok else 1


if __name__ == "__main__":
    raise SystemExit(main())
