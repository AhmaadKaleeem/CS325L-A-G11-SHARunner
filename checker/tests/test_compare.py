"""sha-compare command line. Usage: test_compare.py <sha-compare binary>"""

import os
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

    def run(*args):
        return subprocess.run([binary, *args], capture_output=True, text=True, timeout=5)

    with tempfile.TemporaryDirectory() as tmp:
        exp, out = Path(tmp, "exp"), Path(tmp, "out")
        for expected, actual, mode, report in CASES:
            exp.write_bytes(expected)
            out.write_bytes(actual)
            got = run(str(exp), str(out), mode)
            if (got.returncode, got.stdout) != (0, report + "\n"):
                print("FAIL", expected, actual, mode, "->", got.returncode, got.stdout)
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
