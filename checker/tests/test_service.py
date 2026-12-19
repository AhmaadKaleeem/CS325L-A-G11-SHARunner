"""The real Checker process against a mock Runner, Contest and GUI.

Usage: test_service.py <sharunner-checker> <sha-compare>
Uses /tmp/sharunner, so it refuses to run while that directory exists.
"""

import json
import os
import select
import shutil
import signal
import subprocess
import sys
import tempfile
import time
from pathlib import Path

ROOT = Path("/tmp/sharunner")
CASES = Path(__file__).resolve().parents[2] / "docs" / "contract-tests" / "cases.json"
SESSION = "c" * 32
CHECKER, COMPARE = (str(Path(a).resolve()) for a in sys.argv[1:3])
failures = 0


def check(what, got, want):
    global failures
    if got != want:
        failures += 1
        print(f"FAIL {what}: got {got!r}, want {want!r}")


class Lines:
    """Complete lines from a non-blocking descriptor."""

    def __init__(self, fd):
        self.fd, self.buf = fd, b""
        os.set_blocking(fd, False)

    def next(self, timeout=10.0):
        end = time.monotonic() + timeout
        while b"\n" not in self.buf:
            if not select.select([self.fd], [], [], max(0, end - time.monotonic()))[0]:
                return None
            data = os.read(self.fd, 4096)
            if not data:
                return None
            self.buf += data
        line, self.buf = self.buf.split(b"\n", 1)
        return line.decode()


class GuiLines(Lines):
    """The GUI stream without the panel's events, which are kept aside in `panel`."""

    def __init__(self, fd):
        super().__init__(fd)
        self.panel = []

    def next(self, timeout=10.0):
        while (line := super().next(timeout)) is not None:
            if not line.startswith(("EVAL|", "TEST|", "VERDICT|")):
                return line
            self.panel.append(line)
        return None


class Checker:
    def __init__(self, problems, compare=COMPARE):
        self.fifo = {}
        for name in ("runner_to_checker", "checker_to_runner", "checker_to_contest"):
            path = ROOT / f"{name}.fifo"
            if not path.exists():
                os.mkfifo(path, 0o600)
            self.fifo[name] = os.open(path, os.O_RDWR | os.O_NONBLOCK)
        self.proc = subprocess.Popen([CHECKER, SESSION, str(problems), compare], start_new_session=True,
                                     stdin=subprocess.PIPE, stdout=subprocess.PIPE)
        self.run = Lines(self.fifo["checker_to_runner"])
        self.contest = Lines(self.fifo["checker_to_contest"])
        self.gui = GuiLines(self.proc.stdout.fileno())

    def runner(self, line):
        os.write(self.fifo["runner_to_checker"], (line + "\n").encode())

    def gui_command(self, line):
        self.proc.stdin.write((line + "\n").encode())
        self.proc.stdin.flush()

    def stop(self, close=True):
        """Close stdin (unless a signal is stopping it); returns the exit status and the GUI
        lines still to come."""
        if close:
            self.proc.stdin.close()
        rest = []
        while (line := self.gui.next()) is not None:
            rest.append(line)
        status = self.proc.wait(timeout=10)
        self.unread = []  # what Contest has not read yet, for checks made after the exit
        while (line := self.contest.next(0.1)) is not None:
            self.unread.append(line)
        for fd in self.fifo.values():
            os.close(fd)
        return status, rest


def submission(sid, problem):
    (ROOT / "stage" / sid).mkdir(parents=True)
    (ROOT / "stage" / sid / "manifest").write_text(problem + "\n")
    (ROOT / "run" / sid).mkdir(parents=True)


def compiled(sid, status="OK"):
    path = f"{ROOT}/run/{sid}/program" if status == "OK" else "-"
    return f"COMPILED|{sid}|{status}|{path}"


def result(sid, test, exit_kind, output):
    path = ROOT / "run" / sid / f"test-{test}.out"
    if output is not None:
        path.write_bytes(output)
    return f"RES|{sid}|{test}|{exit_kind}|12|1536|{path}"


def no_children(pid):
    end = time.monotonic() + 5
    while time.monotonic() < end:
        kids = "".join(p.read_text() for p in Path(f"/proc/{pid}/task").glob("*/children"))
        if not kids.strip():
            return True
        time.sleep(0.01)
    return False


def problem(directory, key, cases, mode=None, samples=None):
    (directory / key).mkdir(parents=True)
    for number, (given, expected) in enumerate(cases, 1):
        (directory / key / f"{number}.in").write_bytes(given)
        (directory / key / f"{number}.out").write_bytes(expected)
    if mode:
        (directory / key / "mode").write_text(mode + "\n")
    if samples is not None:
        (directory / key / "samples").write_text(samples)
        (directory / key / "statement.txt").write_text("Add the two numbers.\n")
        (directory / key / "solution.txt").write_text("Read both numbers and add them.\n")


def judge(c, sid, key, outputs, exit_kind="EXIT:0"):
    """Drive one submission like the Runner would; returns (verdict line, release line)."""
    submission(sid, key)
    c.runner(compiled(sid))
    for test, output in enumerate(outputs, 1):
        check(f"{sid[:2]} RUN {test}", c.run.next(), f"RUN|{sid}|{test}|{ROOT}/tests/{key}/{test}.in")
        c.runner(result(sid, test, exit_kind, output))
    return c.contest.next(), c.gui.next()


def verdict(sid, name, ratio):
    return f"VERDICT|{sid}|{name}|{ratio}", f"RELEASE|{sid}"


def scenarios(problems):
    c = Checker(problems)
    check("ready", c.gui.next(), f"READY|{SESSION}")
    published = ROOT / "tests" / "two" / "1.out"
    check("published copy is read-only", published.stat().st_mode & 0o777, 0o400)
    check("solution guide stays outside the tests", published.with_name("solution.txt").exists(), False)

    key = "created-during-contest"
    draft = ".draft-problem"
    problem(problems, draft, [(b"7\n", b"49\n")], samples="1\n")
    check("unpublished draft", (ROOT / "tests" / key).exists(), False)
    (problems / draft).rename(problems / key)
    new_id = "d1" * 16
    check("judge a new problem", judge(c, new_id, key, [b"49\n"]), verdict(new_id, "AC", "1/1"))

    # contract cases, stimuli and expected lines straight from the shared fixtures
    cases = {case["id"]: case for case in json.loads(CASES.read_text())["cases"]}
    sid = "a" * 32
    submission(sid, "sum-01")
    stimuli = [s["value"] for s in cases["CT-03"]["stimuli"] if s["channel"] == "runner_to_checker"]
    (ROOT / "run" / sid / "test-1.out").write_bytes(b"5\n")
    os.write(c.fifo["runner_to_checker"], stimuli[0].encode())
    check("CT-03 RUN", c.run.next() + "\n", cases["CT-03"]["expected"][0]["value"])
    os.write(c.fifo["runner_to_checker"], "".join(stimuli[1:]).encode())
    check("CT-03 VERDICT", c.contest.next() + "\n", cases["CT-03"]["expected"][1]["value"])
    check("CT-03 RELEASE", c.gui.next(), f"RELEASE|{sid}")
    check("CT-03 one verdict only", c.contest.next(0.3), None)

    ce = "b" * 32
    submission(ce, "two")
    c.runner(compiled(ce, "CE"))
    check("CE", (c.contest.next(), c.gui.next()), verdict(ce, "CE", "0/0"))

    for sid, key, outputs, exit_kind, want in [
        ("1" * 32, "two", [b"1  \n\n", b"2\t\n"], "EXIT:0", ("AC", "2/2")),  # AT-04
        ("2" * 32, "two", [b"1\n", b"3\n"], "EXIT:0", ("WA", "1/2")),
        ("3" * 32, "strict", [b"1 \n"], "EXIT:0", ("WA", "0/1")),
        ("4" * 32, "two", [b""], "EXIT:1", ("RE", "0/2")),
        ("5" * 32, "two", [b""], "SIG:11", ("RE", "0/2")),
        ("6" * 32, "two", [b""], "TLE", ("TLE", "0/2")),
        ("7" * 32, "two", [b""], "MLE", ("MLE", "0/2")),
        ("8" * 32, "two", [None], "EXIT:0", ("IE", "0/2")),  # output file missing
    ]:
        check(want, judge(c, sid, key, outputs, exit_kind), verdict(sid, *want))

    unknown = "9" * 32
    submission(unknown, "no-such-problem")
    c.runner(compiled(unknown))
    check("unknown problem", (c.contest.next(), c.gui.next()), verdict(unknown, "IE", "0/0"))

    many = [str(n) * 16 for n in (41, 42, 43, 45, 46)]
    for sid in many:
        submission(sid, "two")
        c.runner(compiled(sid))
    runs = sorted(c.run.next() for _ in many)
    check("parallel RUN", runs, [f"RUN|{s}|1|{ROOT}/tests/two/1.in" for s in many])
    for sid in many:
        c.runner(result(sid, 1, "EXIT:0", b"1\n"))
    runs = sorted(c.run.next() for _ in many)
    check("parallel RUN 2", runs, [f"RUN|{s}|2|{ROOT}/tests/two/2.in" for s in many])
    for sid in many:
        c.runner(result(sid, 2, "EXIT:0", b"2\n"))
    check("parallel verdicts", sorted(c.contest.next() for _ in many),
          [f"VERDICT|{s}|AC|2/2" for s in many])
    check("parallel releases", sorted(c.gui.next() for _ in many), [f"RELEASE|{s}" for s in many])
    check("comparators reaped", no_children(c.proc.pid), True)

    # G11-H-M7: what the Problems and Tests panel is told. Test 1 of "two" is a sample.
    shown = [line for line in c.gui.panel if "2" * 32 in line]
    check("panel events", shown, [
        f"EVAL|{'2' * 32}|two|2",
        f"TEST|{'2' * 32}|1|AC|0|{ROOT}/run/{'2' * 32}/test-1.out",
        f"TEST|{'2' * 32}|2|WA|0|-",
        f"VERDICT|{'2' * 32}|WA|1/2",
    ])

    # AT-05 / CT-08: Runner dies mid-evaluation
    down = "f" * 32
    submission(down, "two")
    c.runner(compiled(down))
    c.run.next()
    c.gui_command(f"SERVICE_DOWN|{'d' * 32}|runner|exit")  # another session: ignored
    check("foreign session", c.contest.next(0.3), None)
    for _ in range(2):
        c.gui_command(f"SERVICE_DOWN|{SESSION}|runner|exit")
    check("runner down", (c.contest.next(), c.gui.next()), verdict(down, "IE", "0/2"))
    check("runner down once", c.contest.next(0.3), None)

    check("stop", c.stop(), (0, [f"STOPPED|{SESSION}"]))


def broken_comparators(problems, work):
    for name, body in [("missing", None), ("garbage", "echo maybe"), ("crash", "echo AC; kill -9 $$"),
                       ("status", "echo AC; exit 3"), ("flood", "yes AC | head -c 100000")]:
        fake = work / f"compare-{name}"
        if body:
            fake.write_text(f"#!/bin/sh\n{body}\n")
            fake.chmod(0o700)
        c = Checker(problems, str(fake))
        c.gui.next()
        sid = format(len(name), "x") + name.encode().hex().ljust(31, "0")[:31]
        check(name, judge(c, sid, "two", [b"1\n"]), verdict(sid, "IE", "0/2"))
        check(f"{name} stop", c.stop(), (0, [f"STOPPED|{SESSION}"]))


def shutdown_waits(problems, work):
    """CT-14: STOPPED only after the running comparator has finished."""
    slow = work / "compare-slow"
    slow.write_text("#!/bin/sh\nsleep 1\necho AC\n")
    slow.chmod(0o700)
    c = Checker(problems, str(slow))
    c.gui.next()
    sid = "0" * 31 + "1"
    submission(sid, "strict")
    c.runner(compiled(sid))
    c.run.next()
    c.runner(result(sid, 1, "EXIT:0", b"1\n"))
    time.sleep(0.3)
    started = time.monotonic()
    status, lines = c.stop()
    check("waited for comparator", time.monotonic() - started > 0.5, True)
    check("drain", (status, lines), (0, [f"RELEASE|{sid}", f"STOPPED|{SESSION}"]))


def signals_and_cancel(problems, work):
    """CT-14, CT-05 (Checker side) and Ctrl+C."""
    slow = work / "compare-slow"  # written by shutdown_waits
    cases = {case["id"]: case for case in json.loads(CASES.read_text())["cases"]}
    req = "d" * 32

    def comparing(c, sid):
        submission(sid, "strict")
        c.runner(compiled(sid))
        c.run.next()
        c.runner(result(sid, 1, "EXIT:0", b"1\n"))
        time.sleep(0.3)  # the comparator is now running

    def ack(sid):
        return f"CANCEL_ACK|{sid}|{req}|STOPPED"

    c = Checker(problems, str(slow))
    c.gui.next()
    c.proc.send_signal(signal.SIGUSR1)
    check("idle status", c.gui.next(), "QUEUE_STATUS|0|0")

    sid = "e1" * 16
    comparing(c, sid)
    started = time.monotonic()
    c.gui_command(f"CANCEL|{sid}|{req}")
    c.gui_command(f"CANCEL|{sid}|{req}")
    check("cancel waits for the comparator", c.gui.next(), ack(sid))
    check("cancel ack delayed", time.monotonic() - started > 0.4, True)
    check("cancelled: no verdict", c.contest.next(0.3), None)

    early = "e2" * 16
    submission(early, "strict")
    c.gui_command(f"CANCEL|{early}|{req}")
    check("cancel before compile", c.gui.next(), ack(early))
    c.runner(compiled(early))
    check("cancelled: no RUN", c.run.next(0.3), None)

    late = "e3" * 16
    submission(late, "strict")
    c.runner(compiled(late))
    c.run.next()
    c.gui_command(f"CANCEL|{late}|{req}")
    check("cancel while executing", c.gui.next(), ack(late))
    c.runner(result(late, 1, "EXIT:0", b"1\n"))
    check("late result: no verdict", c.contest.next(0.3), None)

    # CT-14 then Ctrl+C: the whole process group gets SIGINT, the comparison still completes
    sid = "e4" * 16
    comparing(c, sid)
    c.proc.send_signal(signal.SIGUSR1)
    check("CT-14 status", c.gui.next() + "\n", cases["CT-14"]["expected"][0]["value"])
    os.killpg(c.proc.pid, signal.SIGINT)
    time.sleep(0.1)
    c.proc.send_signal(signal.SIGUSR1)
    check("status while draining", c.gui.next(), "QUEUE_STATUS|0|1")
    check("comparison survives Ctrl+C", c.contest.next(), f"VERDICT|{sid}|AC|1/1")
    status, lines = c.stop(close=False)
    check("SIGINT drain", (status, lines), (0, [f"RELEASE|{sid}", f"STOPPED|{SESSION}"]))

    c = Checker(problems, str(slow))
    c.gui.next()
    sid = "e5" * 16
    comparing(c, sid)
    c.proc.send_signal(signal.SIGINT)
    time.sleep(0.1)
    c.gui_command(f"CANCEL|{sid}|{req}")
    status, lines = c.stop(close=False)
    check("cancel during drain", (status, lines), (0, [ack(sid), f"STOPPED|{SESSION}"]))
    check("no verdict after cancel", c.unread, [])

    # the Runner exiting during a Ctrl+C shutdown is not a failure: no IE is made up
    c = Checker(problems, str(slow))
    c.gui.next()
    waiting = "e6" * 16
    submission(waiting, "strict")
    c.runner(compiled(waiting))
    c.run.next()
    sid = "e7" * 16
    comparing(c, sid)
    c.proc.send_signal(signal.SIGINT)
    time.sleep(0.1)
    c.gui_command(f"SERVICE_DOWN|{SESSION}|runner|exit")
    check("only the real verdict", c.contest.next(), f"VERDICT|{sid}|AC|1/1")
    status, lines = c.stop(close=False)
    check("runner exit during shutdown", (status, lines), (0, [f"RELEASE|{sid}", f"STOPPED|{SESSION}"]))
    check("no IE", c.unread, [])

    # STOPPED is the last word, even while another channel is still draining
    c = Checker(problems, str(slow))
    c.gui.next()
    for chunk in (b"junk\n" * 800, b"\n"):  # fill the Contest FIFO to the last byte
        try:
            while True:
                os.write(c.fifo["checker_to_contest"], chunk)
        except BlockingIOError:
            pass
    sid = "e8" * 16
    submission(sid, "strict")
    c.runner(compiled(sid, "CE"))
    check("release while Contest is full", c.gui.next(), f"RELEASE|{sid}")
    c.proc.send_signal(signal.SIGINT)
    check("stopped", c.gui.next(), f"STOPPED|{SESSION}")
    c.proc.send_signal(signal.SIGUSR1)
    time.sleep(0.2)
    while (line := c.contest.next()) not in (None, f"VERDICT|{sid}|CE|0/0"):
        pass
    check("queued verdict still delivered", line, f"VERDICT|{sid}|CE|0/0")
    check("nothing after STOPPED", c.stop(close=False), (0, []))


def bad_problems(work):
    for name, files in [("gap", ["1.in", "1.out", "3.in", "3.out"]), ("no-out", ["1.in"]),
                        ("empty", []), ("lost-input", ["1.in", "1.out", "2.out"]),
                        ("misnamed", ["1.in", "1.out", "2.In", "2.out"])]:
        directory = work / f"bad-{name}"
        (directory / "p").mkdir(parents=True)
        for f in files:
            (directory / "p" / f).write_text("1\n")
        c = Checker(directory)
        check(f"{name} problem refused", (c.gui.next(), c.proc.wait(timeout=10)), (None, 1))
        c.stop()

    for name, samples in [("too-many", "2\n"), ("negative", "-1\n"), ("words", "one\n"), ("blank", "")]:
        directory = work / f"samples-{name}"
        problem(directory, "p", [(b"1\n", b"1\n")], samples=samples)
        c = Checker(directory)
        check(f"{name} sample count refused", (c.gui.next(), c.proc.wait(timeout=10)), (None, 1))
        c.stop()


def main():
    if ROOT.exists():
        print(f"{ROOT} exists; stop SHA Runner and remove it first")
        return 1
    ROOT.mkdir(mode=0o700)
    try:
        with tempfile.TemporaryDirectory() as tmp:
            work = Path(tmp)
            problems = work / "problems"
            problem(problems, "sum-01", [(b"2 3\n", b"5\n")])
            problem(problems, "two", [(b"a\n", b"1\n"), (b"b\n", b"2\n")], samples="1\n")
            problem(problems, "strict", [(b"a\n", b"1\n")], "exact")
            scenarios(problems)
            shutil.rmtree(ROOT / "stage")
            shutil.rmtree(ROOT / "run")
            broken_comparators(problems, work)  # also a second start over published files
            shutdown_waits(problems, work)
            signals_and_cancel(problems, work)
            bad_problems(work)
    finally:
        shutil.rmtree(ROOT)
    return 1 if failures else 0


if __name__ == "__main__":
    raise SystemExit(main())
