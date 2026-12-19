"""EXP-04: cleanup time of Cancel and Clean Kill.

A judged Python program builds a process tree, then the test sends CANCEL to the Runner.
The test measures the time from CANCEL to the CLEANUP frame and the number of reaped processes.
Run: RUNNER=/path/to/sharunner-runner python3 experiment.py --output results/run1
"""
import argparse
import csv
import os
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "module1-242820" / "tests" / "runner" / "adversarial"))
from harness import Session, leftovers  # noqa: E402

REQUEST_ID = "e" * 32
SIZES = (1, 2, 4, 8, 16, 32, 64)
DEPTHS = (1, 4, 8)
SETTLE_S = 1.2

# The program reads "n depth stubborn". It makes a chain of `depth` processes and spreads
# n leaf processes over the chain. A stubborn program ignores SIGTERM in every process.
PROGRAM = '''\
import os, signal, sys, time
n, depth, stubborn = (int(x) for x in sys.stdin.read().split())
if stubborn:
    signal.signal(signal.SIGTERM, signal.SIG_IGN)

def leaf():
    time.sleep(600)
    os._exit(0)

def level(k, leaves):
    for _ in range(leaves):
        if os.fork() == 0:
            leaf()
    if k > 1 and os.fork() == 0:
        level(k - 1, leaves)
        os._exit(0)
    time.sleep(600)

share, extra = divmod(n, depth)
level(depth, share)
'''


def one_trial(binary, n, depth, stubborn):
    s = Session(bin=binary)
    try:
        sid = s.sid(1)
        s.sub(sid, "python", s.stage(sid, PROGRAM, "job.py"), 600000, 1048576)
        if s.reply.frame(30)[:3] != ["COMPILED", sid, "OK"]:
            raise RuntimeError("compile failed")
        s.run(sid, 1, f"{n} {depth} {stubborn}\n")
        time.sleep(SETTLE_S)
        start = time.monotonic()
        s.control(f"CANCEL|{sid}|{REQUEST_ID}\n")
        reaped = remaining = None
        status = "TIMEOUT"
        while time.monotonic() - start < 20:
            frame = s.ctl.frame(1)
            if frame and frame != "EOF" and frame[0] == "CLEANUP" and frame[3] in ("CLEANED", "FAILED"):
                latency_ms = (time.monotonic() - start) * 1000
                status, reaped, remaining = frame[3], int(frame[4]), int(frame[5])
                break
        else:
            latency_ms = (time.monotonic() - start) * 1000
        time.sleep(0.3)
        left = len([p for p in leftovers() if str(s.root) in p[3] and int(p[0]) != s.p.pid])
        return latency_ms, status, reaped, remaining, left
    finally:
        s.stop()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--output", required=True)
    ap.add_argument("--trials", type=int, default=5)
    ap.add_argument("--runner", default=os.environ.get("RUNNER", "sharunner-runner"))
    args = ap.parse_args()
    out = Path(args.output)
    out.mkdir(parents=True, exist_ok=True)
    with open(out / "trials.csv", "w", newline="") as handle:
        w = csv.writer(handle)
        w.writerow(["spawned", "depth", "stubborn", "trial", "latency_ms", "status", "reaped", "remaining", "left_after"])
        for stubborn in (0, 1):
            for depth in DEPTHS:
                for n in SIZES:
                    if n < depth:
                        continue
                    for trial in range(args.trials):
                        row = one_trial(args.runner, n, depth, stubborn)
                        w.writerow([n, depth, stubborn, trial, f"{row[0]:.1f}", *row[1:]])
                        handle.flush()
                    print(f"stubborn={stubborn} depth={depth} n={n} done", flush=True)


if __name__ == "__main__":
    main()
