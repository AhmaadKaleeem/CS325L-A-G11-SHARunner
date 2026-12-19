import subprocess
import sys


def run_session(exe: str, lines: list[str]) -> list[str]:
    proc = subprocess.run(
        [exe],
        input="\n".join(lines) + "\n",
        text=True,
        capture_output=True,
        timeout=10,
        check=True,
    )
    return [ln for ln in proc.stdout.splitlines() if ln]


def main() -> int:
    exe = sys.argv[1]

    # Live run with duplicate and post-AC events.
    events = [
        "SCORE|id1|sum-01|alice|WA|60000",
        "SCORE|id2|sum-01|alice|AC|300000",
        "SCORE|id2|sum-01|alice|AC|300000",  # duplicate id -> applied=0
        "SCORE|id3|sum-01|bob|AC|240000",
        "SCORE|id4|sum-01|alice|WA|360000",  # post-AC ignored
        "STANDINGS",
        "QUIT",
    ]
    out = run_session(exe, events)
    assert "DONE|id2|1" in out
    assert "DONE|id2|0" in out
    # Last STANDINGS output should rank bob (1, 4 min) ahead of alice (1, 25 min).
    last_done = len(out) - 1 - out[::-1].index("DONE|-|0")
    rows = [ln for ln in out[last_done - 2 : last_done] if ln.startswith("ROW|")]
    assert len(rows) == 2
    assert rows[0].startswith("ROW|1|bob|1|4|240000|sum-01:AC:0:4"), rows
    assert rows[1].startswith("ROW|2|alice|1|25|300000|sum-01:AC:1:5"), rows

    # Replay without duplicate gives identical final standings.
    replay = [
        "SCORE|id1|sum-01|alice|WA|60000",
        "SCORE|id2|sum-01|alice|AC|300000",
        "SCORE|id3|sum-01|bob|AC|240000",
        "SCORE|id4|sum-01|alice|WA|360000",
        "STANDINGS",
        "QUIT",
    ]
    out2 = run_session(exe, replay)
    last_done2 = len(out2) - 1 - out2[::-1].index("DONE|-|0")
    rows2 = [ln for ln in out2[last_done2 - 2 : last_done2] if ln.startswith("ROW|")]
    assert rows == rows2, (rows, rows2)

    print("test_score_cli: passed")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
