"""Real Runner and real Checker together.

This test plays Contest (SUB in, VERDICT out) and the GUI (Checker stdin and stdout).
Nothing else is mocked: programs are compiled, run and compared.

Usage: runner_checker_test.py <sharunner-runner> <sharunner-checker> <sha-compare>
Uses /tmp/sharunner, so it refuses to run while that directory exists.
"""

import math
import os
import queue
import select
import statistics
import shutil
import subprocess
import sys
import tempfile
import threading
import time
import unittest
from pathlib import Path

RUNNER, CHECKER, COMPARE = (os.path.abspath(p) for p in sys.argv[1:4])
del sys.argv[1:4]
ROOT = Path('/tmp/sharunner')
SESSION = 'c' * 32
FIFOS = ('contest_to_runner', 'checker_to_runner', 'runner_to_checker', 'checker_to_contest')

SUM_C = '#include <stdio.h>\nint main(){int a,b;scanf("%d %d",&a,&b);printf("%d\\n",a+b);return 0;}\n'
WRONG_C = '#include <stdio.h>\nint main(){int a,b;scanf("%d %d",&a,&b);printf("%d\\n",a+b+1);return 0;}\n'
LOOP_C = 'int main(){for(;;);}\n'
CRASH_C = '#include <stdlib.h>\nint main(){abort();}\n'
EXIT1_C = 'int main(){return 1;}\n'
BAD_C = 'int main( { this is not C }\n'
BIG_C = ('#include <stdio.h>\n#include <stdlib.h>\n'
         'int main(){volatile char*p=malloc(400u<<20);if(!p)return 3;'
         'for(unsigned i=0;i<(400u<<20);i+=4096)p[i]=1;printf("%d\\n",p[4096]);return 0;}\n')


class Lines:
    """Newline-framed reader on a FIFO file descriptor."""

    def __init__(self, fd):
        self.fd, self.buf = fd, b''

    def next(self, timeout=30.0):
        end = time.monotonic() + timeout
        while b'\n' not in self.buf:
            left = end - time.monotonic()
            if left <= 0 or not select.select([self.fd], [], [], left)[0]:
                return None
            chunk = os.read(self.fd, 65536)
            if not chunk:
                return None
            self.buf += chunk
        line, self.buf = self.buf.split(b'\n', 1)
        return line.decode(errors='replace')


class GuiReader:
    """Reads the Checker's stdout all the time. A full pipe would stop the Checker."""

    def __init__(self, stream):
        self.lines = queue.Queue()
        threading.Thread(target=self._pump, args=(stream,), daemon=True).start()

    def _pump(self, stream):
        for raw in stream:
            self.lines.put(raw.decode(errors='replace').rstrip('\n'))

    def next(self, timeout=30.0):
        try:
            return self.lines.get(timeout=timeout)
        except queue.Empty:
            return None


class Stack(unittest.TestCase):
    """One session: a Runner and a Checker on shared FIFOs, a problem with three tests."""

    @classmethod
    def setUpClass(cls):
        if ROOT.exists():
            raise RuntimeError(f'{ROOT} exists; remove it before the test')
        ROOT.mkdir(mode=0o700)
        os.chmod(ROOT, 0o700)
        cls.fd = {}
        for name in FIFOS:
            os.mkfifo(ROOT / f'{name}.fifo', 0o600)
            cls.fd[name] = os.open(ROOT / f'{name}.fifo', os.O_RDWR | os.O_NONBLOCK)
        cls.contest = Lines(cls.fd['checker_to_contest'])
        problems = Path(tempfile.mkdtemp(prefix='shaprob'))
        cls.problems = problems
        cls.make_problem('sum', [(b'1 2\n', b'3\n'), (b'10 20\n', b'30\n'), (b'-5 5\n', b'0\n')])
        cls.checker = subprocess.Popen([CHECKER, SESSION, str(problems), COMPARE], start_new_session=True,
                                       stdin=subprocess.PIPE, stdout=subprocess.PIPE)
        cls.gui = GuiReader(cls.checker.stdout)
        ready = cls.gui.next(10)
        if ready != f'READY|{SESSION}':
            raise RuntimeError(f'Checker not ready: {ready!r}')
        cls.runner = subprocess.Popen([RUNNER, str(ROOT)], stdin=subprocess.DEVNULL,
                                      stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, start_new_session=True)
        cls.count = 0

    @classmethod
    def make_problem(cls, key, cases):
        d = cls.problems / key
        d.mkdir()
        for n, (given, want) in enumerate(cases, 1):
            (d / f'{n}.in').write_bytes(given)
            (d / f'{n}.out').write_bytes(want)

    @classmethod
    def tearDownClass(cls):
        cls.checker.stdin.close()
        for p in (cls.checker, cls.runner):
            try:
                p.terminate()
                p.wait(timeout=10)
            except Exception:
                p.kill()
        for fd in cls.fd.values():
            os.close(fd)
        shutil.rmtree(ROOT, ignore_errors=True)
        shutil.rmtree(cls.problems, ignore_errors=True)

    def submit(self, source, problem='sum', tl=1000, ml=262144, lang='c', on_wait=None):
        """Send SUB as Contest does. Returns the submission id."""
        type(self).count += 1
        sid = f'{self.count:032x}'
        stage = ROOT / 'stage' / sid
        stage.mkdir(parents=True)
        (stage / 'manifest').write_text(problem + '\n')
        src = stage / ('main.' + ('c' if lang == 'c' else 'cpp'))
        src.write_text(source)
        frame = f'SUB|{sid}|{lang}|{src}|{tl}|{ml}\n'.encode()
        deadline = time.monotonic() + 30
        while True:
            try:
                os.write(self.fd['contest_to_runner'], frame)
                break
            except BlockingIOError:
                if time.monotonic() >= deadline:
                    self.fail(f'Runner did not accept SUB {sid} within 30 seconds')
                if on_wait:
                    on_wait()
                time.sleep(0.005)
        return sid

    def verdict(self, sid, timeout=60):
        """Wait for the VERDICT of sid. Returns (name, ratio)."""
        end = time.monotonic() + timeout
        while time.monotonic() < end:
            line = self.contest.next(end - time.monotonic())
            if line is None:
                break
            parts = line.split('|')
            if parts[0] == 'VERDICT' and parts[1] == sid:
                return parts[2], parts[3]
        self.fail(f'no VERDICT for {sid}')

    def judge(self, source, **kw):
        return self.verdict(self.submit(source, **kw))

    def test_01_accepted(self):
        self.assertEqual(self.judge(SUM_C), ('AC', '3/3'))

    def test_02_wrong_answer(self):
        self.assertEqual(self.judge(WRONG_C), ('WA', '0/3'))

    def test_03_compile_error(self):
        self.assertEqual(self.judge(BAD_C)[0], 'CE')

    def test_04_time_limit(self):
        self.assertEqual(self.judge(LOOP_C, tl=500)[0], 'TLE')

    def test_05_runtime_error_signal(self):
        self.assertEqual(self.judge(CRASH_C)[0], 'RE')

    def test_06_runtime_error_exit_code(self):
        self.assertEqual(self.judge(EXIT1_C)[0], 'RE')

    def test_07_memory_limit(self):
        self.assertEqual(self.judge(BIG_C, ml=65536)[0], 'MLE')

    def test_08_unknown_problem_is_internal_error(self):
        self.assertEqual(self.judge(SUM_C, problem='nope')[0], 'IE')

    def test_09_cpp_accepted(self):
        src = ('#include <iostream>\nint main(){int a,b;std::cin>>a>>b;std::cout<<a+b<<"\\n";}\n')
        self.assertEqual(self.judge(src, lang='cpp'), ('AC', '3/3'))

    def test_10_many_submissions_get_one_verdict_each(self):
        ids = [self.submit(SUM_C if n % 2 else WRONG_C) for n in range(12)]
        want = {sid: ('AC', '3/3') if n % 2 else ('WA', '0/3') for n, sid in enumerate(ids)}
        got, end = {}, time.monotonic() + 120
        while len(got) < len(ids) and time.monotonic() < end:
            line = self.contest.next(max(0.1, end - time.monotonic()))
            if line and line.startswith('VERDICT|'):
                _, sid, name, ratio = line.split('|')
                self.assertNotIn(sid, got, 'two verdicts for one id')
                got[sid] = (name, ratio)
        self.assertEqual(got, want)

    def test_10b_heavy_load(self):
        """LOAD submissions of five kinds at once: one correct verdict each, no leaks."""
        n = int(os.environ.get('LOAD', '100'))
        kinds = [(SUM_C, ('AC', '3/3'), {}), (WRONG_C, ('WA', '0/3'), {}), (CRASH_C, ('RE', '0/3'), {}),
                 (LOOP_C, ('TLE', '0/3'), {'tl': 200}), (BAD_C, ('CE', '0/0'), {})]
        want, got, submitted, observed = {}, {}, {}, {}
        begin = time.monotonic()

        def alive():
            for name, p in (('Checker', self.checker), ('Runner', self.runner)):
                self.assertIsNone(p.poll(), f'{name} exited with {p.returncode} after {len(got)} verdicts')

        def collect(wait):
            """Read verdicts, as Contest must: a full FIFO stops the Checker."""
            line = self.contest.next(wait)
            if line is None:
                alive()
            elif line.startswith('VERDICT|'):
                _, sid, name, ratio = line.split('|')
                self.assertNotIn(sid, got, 'two verdicts for one id')
                got[sid] = (name, ratio)
                observed[sid] = time.monotonic()

        for i in range(n):
            src, expect, kw = kinds[i % len(kinds)]
            sid = self.submit(src, on_wait=lambda: collect(0.001), **kw)
            submitted[sid] = time.monotonic()
            want[sid] = expect
        end = time.monotonic() + 600
        while len(got) < n and time.monotonic() < end:
            collect(2.0)
        took = time.monotonic() - begin
        wrong = {s: (got.get(s), w) for s, w in want.items() if got.get(s) != w}
        self.assertEqual(wrong, {})
        self.assertEqual(set(got), set(want))
        print(f'\n[load] {n} submissions judged in {took:.1f} s ({n / took:.1f} per second)')
        latencies_ms = sorted((observed[sid] - submitted[sid]) * 1000 for sid in want)
        p95_ms = latencies_ms[math.ceil(0.95 * n) - 1]
        print(f'[load] SUB-to-observed-VERDICT p50 {statistics.median(latencies_ms):.0f} ms, p95 {p95_ms:.0f} ms')
        for p in (self.runner, self.checker):
            fds = len(os.listdir(f'/proc/{p.pid}/fd'))
            rss = int([l for l in open(f'/proc/{p.pid}/status') if l.startswith('VmRSS')][0].split()[1])
            print(f'[load] pid {p.pid}: {fds} open fds, {rss // 1024} MiB RSS')
            self.assertLess(fds, 64)

    def test_11_cancel_stops_a_running_submission(self):
        sid = self.submit(LOOP_C, tl=3000)
        time.sleep(1.5)
        self.checker.stdin.write(f'CANCEL|{sid}|{"d" * 32}\n'.encode())
        self.checker.stdin.flush()
        seen = None
        end = time.monotonic() + 15
        while time.monotonic() < end:
            line = self.gui.next(end - time.monotonic())
            if line and line.startswith('CANCEL_ACK|'):
                seen = line
                break
        self.assertEqual(seen, f'CANCEL_ACK|{sid}|{"d" * 32}|STOPPED')

    def test_99_services_survive(self):
        self.assertIsNone(self.runner.poll(), 'Runner exited')
        self.assertIsNone(self.checker.poll(), 'Checker exited')
        self.assertEqual(self.judge(SUM_C), ('AC', '3/3'))


if __name__ == '__main__':
    unittest.main(verbosity=2)
