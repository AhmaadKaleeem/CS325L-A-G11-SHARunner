"""Run the IPC contract cases against the library and check them with verify.py.

Usage: contract_adapter.py <contract_observe binary>
Only stimuli are read from cases.json; observations come from the binary.
"""

import json
import subprocess
import sys
import tempfile
from pathlib import Path

CONTRACTS = Path(__file__).resolve().parents[3] / "docs" / "contract-tests"
CASES = ("CT-01", "CT-02")


def observe(binary, case, workdir):
    args = [binary]
    for index, event in enumerate(case["stimuli"]):
        channel = event["channel"].removesuffix(".chunk")
        if channel == "writer":
            args += [channel, "-"]
            continue
        chunk = workdir / f"{case['id']}-{index}"
        chunk.write_bytes(event["value"].encode())
        args += [channel, str(chunk)]
    out = subprocess.run(args, check=True, capture_output=True, text=True).stdout
    return [dict(zip(("channel", "value"), line.split(" ", 1))) for line in out.splitlines()]


def main():
    cases = json.loads((CONTRACTS / "cases.json").read_text(encoding="utf-8"))["cases"]
    with tempfile.TemporaryDirectory() as tmp:
        workdir = Path(tmp)
        observed = {c["id"]: observe(sys.argv[1], c, workdir) for c in cases if c["id"] in CASES}
        result = workdir / "observations.json"
        result.write_text(json.dumps(observed), encoding="utf-8")
        verify = [sys.executable, str(CONTRACTS / "verify.py"), str(result), *CASES]
        return subprocess.run(verify).returncode


if __name__ == "__main__":
    raise SystemExit(main())
