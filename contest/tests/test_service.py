import os
import re
import select
import shutil
import signal
import subprocess
import sys
import tempfile
import time

ROOT = "/tmp/sharunner"
SESSION = "0123456789abcdef0123456789abcdef"
CONTEST_DURATION_MS = 6000


def make_fifos():
    if os.path.exists(ROOT):
        raise RuntimeError(f"{ROOT} already exists; clean it before running test_service.py")
    os.makedirs(ROOT, mode=0o700)
    for name in (
        "contest_to_runner.fifo",
        "runner_to_checker.fifo",
        "checker_to_runner.fifo",
        "checker_to_contest.fifo",
    ):
        os.mkfifo(os.path.join(ROOT, name), 0o600)


def open_fifo_rw(path):
    fd = os.open(path, os.O_RDWR | os.O_NONBLOCK)
    return fd


def read_lines(fd, buf, timeout=3.0):
    deadline = time.monotonic() + timeout
    lines = []
    while time.monotonic() < deadline:
        r, _, _ = select.select([fd], [], [], max(0.01, deadline - time.monotonic()))
        if not r:
            continue
        try:
            chunk = os.read(fd, 4096)
        except BlockingIOError:
            continue
        if not chunk:
            break
        buf += chunk
        while b"\n" in buf:
            ln, buf = buf.split(b"\n", 1)
            lines.append(ln.decode("utf-8"))
        if lines:
            return lines, buf
    return lines, buf


def wait_for_line(proc_stdout, prefix, timeout=5.0):
    fd = proc_stdout.fileno()
    os.set_blocking(fd, False)
    deadline = time.monotonic() + timeout
    buf = b""
    seen = []
    while time.monotonic() < deadline:
        r, _, _ = select.select([fd], [], [], 0.05)
        if r:
            try:
                chunk = os.read(fd, 4096)
            except BlockingIOError:
                chunk = b""
            if chunk:
                buf += chunk
                while b"\n" in buf:
                    ln, buf = buf.split(b"\n", 1)
                    s = ln.decode("utf-8")
                    seen.append(s)
                    if s.startswith(prefix):
                        return s, seen, buf
    raise AssertionError(f"timed out waiting for {prefix!r}; seen={seen}")


def drain_until(fd, buf, predicate, timeout=5.0):
    deadline = time.monotonic() + timeout
    seen = []
    while time.monotonic() < deadline:
        r, _, _ = select.select([fd], [], [], 0.05)
        if r:
            try:
                chunk = os.read(fd, 4096)
            except BlockingIOError:
                chunk = b""
            if chunk:
                buf += chunk
                while b"\n" in buf:
                    ln, buf = buf.split(b"\n", 1)
                    s = ln.decode("utf-8")
                    seen.append(s)
                    if predicate(s, seen):
                        return seen, buf
    raise AssertionError(f"timed out draining; seen={seen}")


def run_test(contest_exe, score_exe):
    tmpdir = tempfile.mkdtemp(prefix="sharunner_contest_test_")
    src_file = os.path.join(tmpdir, "sol.cpp")
    save_file = os.path.join(tmpdir, "standings.txt")
    with open(src_file, "w") as f:
        f.write("int main(){return 0;}\n")

    make_fifos()
    fd_c2r = open_fifo_rw(os.path.join(ROOT, "contest_to_runner.fifo"))
    fd_c2c = open_fifo_rw(os.path.join(ROOT, "checker_to_contest.fifo"))

    proc = subprocess.Popen(
        [
            contest_exe,
            SESSION,
            score_exe,
            "--duration-ms",
            str(CONTEST_DURATION_MS),
            "--tl-ms",
            "1000",
            "--ml-kb",
            "65536",
            "--save-path",
            save_file,
        ],
        stdin=subprocess.PIPE,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
    )

    stalled_scorer = None
    try:
        gui_buf = b""
        c2r_buf = b""
        gui_fd = proc.stdout.fileno()
        os.set_blocking(gui_fd, False)

        # 1. Handshake READY -> START
        ln, _, gui_buf = wait_for_line(proc.stdout, f"READY|{SESSION}")
        started = time.monotonic()
        proc.stdin.write(f"START|{SESSION}\n".encode())
        proc.stdin.flush()

        # 2. Submit WA then AC for alice, check 20 min penalty.
        proc.stdin.write(f"SUBMIT|alice|sum-01|cpp|{src_file}\n".encode())
        proc.stdin.flush()
        sub_lines, c2r_buf = read_lines(fd_c2r, c2r_buf)
        assert len(sub_lines) == 1 and sub_lines[0].startswith("SUB|"), sub_lines
        id1 = sub_lines[0].split("|")[1]
        assert re.fullmatch(r"[0-9a-f]{32}", id1)
        assert os.path.isfile(os.path.join(ROOT, "stage", id1, "manifest"))
        with open(os.path.join(ROOT, "stage", id1, "manifest")) as mf:
            assert mf.read() == "sum-01\n"

        os.write(fd_c2c, f"VERDICT|{id1}|WA|0/3\n".encode())
        # Duplicate VERDICT must be ignored!
        os.write(fd_c2c, f"VERDICT|{id1}|WA|0/3\n".encode())
        seen, gui_buf = drain_until(
            gui_fd, gui_buf, lambda s, _: s.startswith("SCORE_END|")
        )
        assert any(s == f"SUB_STATUS|{id1}|alice|sum-01|cpp|Judged|WA|0/3" for s in seen), seen

        # Submit AC for alice
        proc.stdin.write(f"SUBMIT|alice|sum-01|cpp|{src_file}\n".encode())
        proc.stdin.flush()
        sub_lines, c2r_buf = read_lines(fd_c2r, c2r_buf)
        id2 = sub_lines[0].split("|")[1]
        os.write(fd_c2c, f"VERDICT|{id2}|AC|3/3\n".encode())
        seen, gui_buf = drain_until(
            gui_fd, gui_buf, lambda s, _: s.startswith("SCORE_END|")
        )
        assert any(s.startswith("SCORE_ROW|1|alice|1|20|") for s in seen), seen

        # 3. Kill sha-score mid-run, then submit for bob and verify replay!
        pkill = subprocess.run(
            ["pgrep", "-P", str(proc.pid), "-f", "sha-score"],
            capture_output=True,
            text=True,
        )
        scorer_pids = [int(x) for x in pkill.stdout.split() if x.strip()]
        assert len(scorer_pids) == 1, f"expected 1 sha-score child, got {scorer_pids}"
        os.kill(scorer_pids[0], signal.SIGKILL)
        time.sleep(0.05)

        proc.stdin.write(f"SUBMIT|bob|sum-01|cpp|{src_file}\n".encode())
        proc.stdin.flush()
        sub_lines, c2r_buf = read_lines(fd_c2r, c2r_buf)
        id3 = sub_lines[0].split("|")[1]
        os.write(fd_c2c, f"VERDICT|{id3}|AC|3/3\n".encode())
        seen, gui_buf = drain_until(
            gui_fd, gui_buf, lambda s, _: s.startswith("SCORE_END|")
        )
        # Replay must have preserved alice's 1 solved / 20 penalty AND added bob!
        assert any(s.startswith("SCORE_ROW|1|bob|1|0|") for s in seen), seen
        assert any(s.startswith("SCORE_ROW|2|alice|1|20|") for s in seen), seen

        # Fill the command pipe before reading replies, then drive both directions.
        burst_ids = []
        burst = memoryview(''.join(f"SUBMIT|burst{idx % 10}|sum-01|cpp|{src_file}\n"
                                   for idx in range(300)).encode())
        gui_in = proc.stdin.fileno()
        os.set_blocking(gui_in, False)

        def write_pending(fd, data):
            try:
                return data[os.write(fd, data):]
            except BlockingIOError:
                return data

        burst = write_pending(gui_in, burst)
        deadline = time.monotonic() + 10.0
        while len(burst_ids) < 300 and time.monotonic() < deadline:
            readable, writable, _ = select.select([fd_c2r, gui_fd], [gui_in] if burst else [], [], 0.1)
            if writable:
                burst = write_pending(gui_in, burst)
            if gui_fd in readable:
                _, gui_buf = read_lines(gui_fd, gui_buf, timeout=0.02)
            if fd_c2r not in readable:
                continue
            sub_lines, c2r_buf = read_lines(fd_c2r, c2r_buf, timeout=0.02)
            for sl in sub_lines:
                assert sl.startswith("SUB|"), sl
                burst_ids.append(sl.split("|")[1])
        os.set_blocking(gui_in, True)
        assert not burst and len(burst_ids) == 300, f"expected 300 SUB frames, got {len(burst_ids)}"
        assert len(set(burst_ids)) == 300, "duplicate submission id in burst"

        # Cancel races: unknown, active (accepted -> later verdict dropped), too_late
        req1 = "11111111111111111111111111111111"
        req2 = "22222222222222222222222222222222"
        req3 = "33333333333333333333333333333333"
        proc.stdin.write(f"CANCEL|{'f'*32}|{req1}\n".encode())
        proc.stdin.flush()
        seen, gui_buf = drain_until(
            gui_fd, gui_buf, lambda s, _: s == f"CANCEL_ACK|{'f'*32}|{req1}|UNKNOWN"
        )

        proc.stdin.write(f"CANCEL|{id3}|{req2}\n".encode())
        proc.stdin.flush()
        seen, gui_buf = drain_until(
            gui_fd, gui_buf, lambda s, _: s == f"CANCEL_ACK|{id3}|{req2}|TOO_LATE"
        )

        proc.stdin.write(f"SUBMIT|carol|sum-01|cpp|{src_file}\n".encode())
        proc.stdin.flush()
        sub_lines, c2r_buf = read_lines(fd_c2r, c2r_buf)
        id4 = sub_lines[0].split("|")[1]
        proc.stdin.write(f"CANCEL|{id4}|{req3}\n".encode())
        proc.stdin.flush()
        seen, gui_buf = drain_until(
            gui_fd, gui_buf, lambda s, _: s == f"CANCEL_ACK|{id4}|{req3}|ACCEPTED"
        )
        # Verdict after cancel must be dropped (carol does not appear in standings).
        os.write(fd_c2c, f"VERDICT|{id4}|AC|3/3\n".encode())
        time.sleep(0.1)

        # 5. Submit at least one second after the contest deadline.
        late_at = started + CONTEST_DURATION_MS / 1000 + 1.1
        time.sleep(max(0, late_at - time.monotonic()))
        proc.stdin.write(f"SUBMIT|dave|sum-01|cpp|{src_file}\n".encode())
        proc.stdin.flush()
        seen, gui_buf = drain_until(
            gui_fd, gui_buf, lambda s, _: "|dave|sum-01|cpp|Late|" in s
        )
        late_lines, c2r_buf = read_lines(fd_c2r, c2r_buf, timeout=0.2)
        assert not late_lines, f"late submission must not reach Runner: {late_lines}"

        # The manager extends the contest: the new length is reported at once and submissions reopen.
        proc.stdin.write(f"DURATION|{SESSION}|600000\n".encode())
        proc.stdin.flush()
        seen, gui_buf = drain_until(
            gui_fd, gui_buf, lambda s, _: s.startswith("CONTEST_TIME|") and s.endswith("|600000")
        )
        proc.stdin.write(f"SUBMIT|dave|sum-01|cpp|{src_file}\n".encode())
        proc.stdin.flush()
        reopened, c2r_buf = read_lines(fd_c2r, c2r_buf)
        assert len(reopened) == 1 and reopened[0].startswith("SUB|"), reopened

        proc.stdin.write(f"DURATION|{SESSION}|1\nSUBMIT|ended|sum-01|cpp|{src_file}\n".encode())
        proc.stdin.flush()
        _, gui_buf = drain_until(
            gui_fd, gui_buf, lambda s, _: s.startswith("CONTEST_TIME|") and s.endswith("|1")
        )
        _, gui_buf = drain_until(gui_fd, gui_buf, lambda s, _: "|ended|sum-01|cpp|Late|" in s)
        late_lines, c2r_buf = read_lines(fd_c2r, c2r_buf, timeout=0.2)
        assert not late_lines, late_lines

        # A full verdict FIFO must not drop terminal GUI updates.
        scorer = subprocess.check_output(["pgrep", "-P", str(proc.pid), "-f", "sha-score"], text=True)
        stalled_scorer = int(scorer.strip())
        os.kill(stalled_scorer, signal.SIGSTOP)
        verdicts = memoryview("".join(f"VERDICT|{sid}|CE|0/0\n" for sid in burst_ids).encode())
        verdicts = write_pending(fd_c2c, verdicts)
        reported = set()
        deadline = time.monotonic() + 10
        while len(reported) < len(burst_ids) and time.monotonic() < deadline:
            readable, writable, _ = select.select([gui_fd], [fd_c2c] if verdicts else [], [], 0.1)
            if writable:
                verdicts = write_pending(fd_c2c, verdicts)
            if gui_fd in readable:
                lines, gui_buf = read_lines(gui_fd, gui_buf, timeout=0.02)
                for line in lines:
                    if line.startswith("SUB_STATUS|") and line.endswith("|Judged|CE|0/0"):
                        sid = line.split("|")[1]
                        assert sid not in reported, f"duplicate terminal update: {sid}"
                        reported.add(sid)
        assert not verdicts and reported == set(burst_ids), f"received {len(reported)} terminal updates"
        seen, gui_buf = drain_until(
            gui_fd, gui_buf, lambda s, _: s.startswith("SCORE_ROW|2|alice|1|20|")
        )
        assert not os.path.exists(f"/proc/{stalled_scorer}"), "stalled scorer was not reaped"

        # 6. SIGINT saves standings and exits cleanly with STOPPED
        proc.send_signal(signal.SIGINT)
        seen, gui_buf = drain_until(
            gui_fd, gui_buf, lambda s, _: s == f"STOPPED|{SESSION}"
        )
        rc = proc.wait(timeout=5)
        assert rc == 0, f"contest exited with {rc}, stderr={proc.stderr.read().decode()}"
        assert os.path.isfile(save_file)
        with open(save_file) as sf:
            saved = sf.read()
            assert "alice" in saved and "bob" in saved and "carol" not in saved, saved

        # No leftover sha-score child
        leftover = subprocess.run(
            ["pgrep", "-P", str(proc.pid)], capture_output=True, text=True
        )
        assert not leftover.stdout.strip(), f"leftover children: {leftover.stdout}"
    finally:
        if stalled_scorer is not None:
            try:
                os.kill(stalled_scorer, signal.SIGCONT)
            except ProcessLookupError:
                pass
        if proc.poll() is None:
            proc.send_signal(signal.SIGINT)
            try:
                proc.wait(timeout=3)
            except subprocess.TimeoutExpired:
                proc.kill()
                proc.wait()
        os.close(fd_c2r)
        os.close(fd_c2c)
        shutil.rmtree(ROOT, ignore_errors=True)
        shutil.rmtree(tmpdir, ignore_errors=True)

    print("test_service: all tests passed")


if __name__ == "__main__":
    run_test(sys.argv[1], sys.argv[2])
