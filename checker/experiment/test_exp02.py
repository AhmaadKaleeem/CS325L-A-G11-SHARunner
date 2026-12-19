"""Properties of the EXP-02 driver output. Usage: test_exp02.py <exp02 binary>"""

import csv
import io
import subprocess
import sys

failures = 0


def check(what, ok):
    global failures
    if not ok:
        failures += 1
        print("FAIL", what)


first, second = (subprocess.run([sys.argv[1]], check=True, capture_output=True, text=True).stdout
                 for _ in range(2))
check("same output every run", first == second)
rows = list(csv.DictReader(io.StringIO(first)))
check("4 patterns x 31 cache sizes", len(rows) == 4 * 31)
for row in rows:
    name = f"{row['pattern']} k={row['slots']}"
    k = int(row["slots"])
    accesses = int(row["accesses"])
    check(f"{name} equal trace length", accesses == 12000)
    for policy in ("fifo", "lru"):
        misses, hit = float(row[f"{policy}_misses"]), float(row[f"{policy}_hit_pct"])
        check(f"{name} {policy} range", 0 < misses <= accesses)
        check(f"{name} {policy} ratio", abs(hit - 100 * (1 - misses / accesses)) < 0.02)
    # six tests read in a loop can never be in a smaller cache when they come round again
    if row["pattern"] == "full" and k < 6:
        check(f"{name} loop larger than cache", float(row["fifo_hit_pct"]) == float(row["lru_hit_pct"]) == 0)
    # independent uniform accesses to 48 files hit about k/48 of the time whatever the policy
    if row["pattern"] == "random":
        for policy in ("fifo", "lru"):
            check(f"{name} {policy} near k/48", abs(float(row[f"{policy}_hit_pct"]) - 100 * k / 48) < 1.5)
raise SystemExit(1 if failures else 0)
