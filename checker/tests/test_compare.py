"""sha-compare command line. Usage: test_compare.py <sha-compare binary>"""

import os
import resource
import subprocess
import sys
import tempfile
from pathlib import Path

# expected, actual, mode, report
CASES = [
    (b"1\n2\n", b"1\n2\n", "exact", "AC"),
    (b"1\n2\n", b"1 \n2\t\r\n\n", "trim", "AC"),
    (b"1\n2\n", b"1\n2", "trim", "AC"),
    (b"1\n2\n", b"1 \n2\n", "exact", "WA line=1"),
    (b"1\n2\n", b"1\n2", "exact", "WA line=2"),
    (b"1\n2\n", b"1\n3\n", "trim", "WA line=2"),
    (b"1\n2\n", b"1\n", "trim", "WA line=2"),
    (b"1\n", b"1\n2\n", "trim", "WA line=2"),
    (b"a\n\nb\n", b"a\nb\n", "trim", "WA line=2"),
    (b" 1\n", b"1\n", "trim", "WA line=1"),
    (b"", b"\n \n", "trim", "AC"),
    (b"a\0b\n", b"a\0c\n", "trim", "WA line=1"),
]


def main():
    binary = sys.argv[1]
    failures = 0

    def run(*args, timeout=5):
        return subprocess.run([binary, *args], capture_output=True, text=True, timeout=timeout)

    with tempfile.TemporaryDirectory() as tmp:
        exp, out = Path(tmp, "exp"), Path(tmp, "out")
        for expected, actual, mode, report in CASES:
            exp.write_bytes(expected)
            out.write_bytes(actual)
            got = run(str(exp), str(out), mode)
            if (got.returncode, got.stdout) != (0, report + "\n"):
                print("FAIL", expected, actual, mode, "->", got.returncode, got.stdout)
                failures += 1

        # hostile output: huge files must cost bounded memory and can never be AC
        exp.write_bytes(b"1\n")
        out.write_bytes(b"")
        os.truncate(out, 700 << 20)
        check_huge = [run(str(exp), str(out), "trim", timeout=60)]
        out.write_bytes(b"1\n" + b"\n" * (20 << 20))
        check_huge.append(run(str(exp), str(out), "trim", timeout=60))  # 16M lines under TSan
        for got, report in zip(check_huge, ("WA line=1\n", "WA line=")):
            if got.returncode != 0 or not got.stdout.startswith(report):
                print("FAIL huge ->", got.returncode, got.stdout)
                failures += 1
        peak_kib = resource.getrusage(resource.RUSAGE_CHILDREN).ru_maxrss
        if peak_kib > 200 * 1024:
            print("FAIL peak memory", peak_kib, "KiB")
            failures += 1

        os.mkfifo(Path(tmp, "fifo"))
        os.symlink(out, Path(tmp, "link"))
        for bad in [(str(exp), str(Path(tmp, "missing")), "trim"), (str(exp), str(Path(tmp, "fifo")), "trim"),
                    (str(exp), str(Path(tmp, "link")), "trim"), (str(exp), tmp, "trim"),
                    (str(exp), str(out), "other"), (str(exp), str(out))]:
            got = run(*bad)
            if (got.returncode, got.stdout) != (2, ""):
                print("FAIL", bad, "->", got.returncode, got.stdout)
                failures += 1
    return 1 if failures else 0


if __name__ == "__main__":
    raise SystemExit(main())
