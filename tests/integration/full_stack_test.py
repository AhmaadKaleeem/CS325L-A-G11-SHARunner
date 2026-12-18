"""Full-stack integration test: real Runner, Checker, Contest, Scorer, and GUI shutdown.

Usage:
  full_stack_test.py <runner> <checker> <compare> <contest> <score> [gui]
"""
import os
import select
import shutil
import signal
import subprocess
import sys
import tempfile
import time
import unittest
from pathlib import Path

RUNNER, CHECKER, COMPARE, CONTEST, SCORE = (os.path.abspath(p) for p in sys.argv[1:6])
GUI = os.path.abspath(sys.argv[6]) if len(sys.argv) > 6 else None
del sys.argv[1:]

ROOT = Path('/tmp/sharunner')
SESSION = 'a' * 32
FIFOS = ('contest_to_runner.fifo', 'runner_to_checker.fifo',
         'checker_to_runner.fifo', 'checker_to_contest.fifo')

SUM_C = '#include <stdio.h>\nint main(){int a,b;scanf("%d %d",&a,&b);printf("%d\\n",a+b);return 0;}\n'
WRONG_C = '#include <stdio.h>\nint main(){int a,b;scanf("%d %d",&a,&b);printf("%d\\n",a+b+1);return 0;}\n'
LOOP_C = 'int main(){for(;;);}\n'
ACTIVE_C = '#include <unistd.h>\nint main(){write(1, "active", 6);for(;;) pause();}\n'


def process_children(pid):
    children = set()
    for task in Path(f'/proc/{pid}/task').glob('*/children'):
        try:
            children.update(map(int, task.read_text().split()))
        except FileNotFoundError:
            continue
    return children


def descendants(pid):
    found = set()
    pending = process_children(pid)
    while pending:
        child = pending.pop()
        found.add(child)
        pending.update(process_children(child) - found)
    return found


def runner_holds_submission_fifo(gui_pid):
    expected = str(ROOT / FIFOS[0])
    for pid in process_children(gui_pid):
        proc = Path(f'/proc/{pid}')
        try:
            if not os.path.samefile(proc / 'exe', RUNNER):
                continue
            for fd in (proc / 'fd').iterdir():
                try:
                    if os.readlink(fd) == expected:
                        return True
                except FileNotFoundError:
                    continue
        except (FileNotFoundError, PermissionError):
            continue
    return False


def wait_for(condition, label, timeout=10):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        value = condition()
        if value:
            return value
        time.sleep(0.025)
    raise AssertionError(f'timeout waiting for {label}')


class Lines:
    def __init__(self, fd):
        self.fd = fd
        os.set_blocking(fd, False)
        self.buf = b''

    def drain(self, timeout=0.05):
        out = []
        end = time.monotonic() + timeout
        while True:
            left = max(0.0, end - time.monotonic())
            if not select.select([self.fd], [], [], left)[0]:
                break
            try:
                chunk = os.read(self.fd, 65536)
            except BlockingIOError:
                break
            if not chunk:
                break
            self.buf += chunk
            while b'\n' in self.buf:
                ln, self.buf = self.buf.split(b'\n', 1)
                out.append(ln.decode(errors='replace'))
        return out


class FullStackTest(unittest.TestCase):
    def setUp(self):
        if ROOT.exists():
            raise RuntimeError(f'{ROOT} exists; clean it before running')
        self.owned_root = False
        self.addCleanup(self.remove_root)
        self.problems = Path(tempfile.mkdtemp(prefix='shafull_prob_'))
        self.addCleanup(shutil.rmtree, self.problems, ignore_errors=True)
        d = self.problems / 'sum-01'
        d.mkdir()
        for n, (inp, out) in enumerate([(b'1 2\n', b'3\n'), (b'10 20\n', b'30\n')], 1):
            (d / f'{n}.in').write_bytes(inp)
            (d / f'{n}.out').write_bytes(out)
        self.srcs = Path(tempfile.mkdtemp(prefix='shafull_src_'))
        self.addCleanup(shutil.rmtree, self.srcs, ignore_errors=True)

    def remove_root(self):
        if self.owned_root:
            shutil.rmtree(ROOT, ignore_errors=True)

    def write_src(self, name, code):
        p = self.srcs / name
        p.write_text(code)
        return str(p)

    def start_services(self, duration_ms, limit_ms):
        ROOT.mkdir(mode=0o700)
        self.owned_root = True
        for name in FIFOS:
            os.mkfifo(ROOT / name, 0o600)

        def start(argv):
            proc = subprocess.Popen(argv, stdin=subprocess.PIPE, stdout=subprocess.PIPE)
            self.addCleanup(self.stop_service, proc)
            return proc

        runner = start([RUNNER, str(ROOT), SESSION])
        checker = start([CHECKER, SESSION, str(self.problems), COMPARE])
        contest = start([CONTEST, SESSION, SCORE, '--duration-ms', str(duration_ms), '--tl-ms', str(limit_ms)])
        r_out = Lines(runner.stdout.fileno())
        c_out = Lines(checker.stdout.fileno())
        k_out = Lines(contest.stdout.fileno())
        return runner, checker, contest, r_out, c_out, k_out

    @staticmethod
    def stop_service(proc):
        if proc.poll() is None:
            proc.send_signal(signal.SIGINT)
            try:
                proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                proc.kill()
                proc.wait(timeout=5)
        proc.stdin.close()
        proc.stdout.close()

    def test_contest_scoring_cancel_late_and_sigint(self):
        runner, checker, contest, r_out, c_out, k_out = self.start_services(4000, 1000)

        try:
            # 1. Wait for READY from all three services.
            ready = set()
            end = time.monotonic() + 10
            while len(ready) < 3 and time.monotonic() < end:
                for tag, reader in (('R', r_out), ('C', c_out), ('K', k_out)):
                    for ln in reader.drain(0.05):
                        if ln == f'READY|{SESSION}':
                            ready.add(tag)
            self.assertEqual(ready, {'R', 'C', 'K'})

            contest.stdin.write(f'START|{SESSION}\n'.encode())
            contest.stdin.flush()

            wa_src = self.write_src('wa.c', WRONG_C)
            ac_src = self.write_src('ac.c', SUM_C)
            loop_src = self.write_src('loop.c', LOOP_C)

            def wait_contest(pred, timeout=20.0):
                seen = []
                deadline = time.monotonic() + timeout
                while time.monotonic() < deadline:
                    for ln in c_out.drain(0.02):
                        if ln.startswith('RELEASE|'):
                            sid = ln.split('|', 1)[1]
                            runner.stdin.write(f'RELEASE|{sid}\n'.encode())
                            runner.stdin.flush()
                    for ln in k_out.drain(0.05):
                        seen.append(ln)
                        if pred(ln, seen):
                            return seen
                raise AssertionError(f'timeout waiting on contest; seen={seen}')

            # 2. AT-07: alice WA then AC, bob AC -> bob rank 1, alice rank 2 (20 min penalty).
            contest.stdin.write(f'SUBMIT|alice|sum-01|c|{wa_src}\n'.encode())
            contest.stdin.flush()
            wait_contest(lambda s, _: s.startswith('SCORE_END|'))

            contest.stdin.write(f'SUBMIT|alice|sum-01|c|{ac_src}\n'.encode())
            contest.stdin.flush()
            wait_contest(lambda s, _: s.startswith('SCORE_END|'))

            contest.stdin.write(f'SUBMIT|bob|sum-01|c|{ac_src}\n'.encode())
            contest.stdin.flush()
            seen = wait_contest(lambda s, _: s.startswith('SCORE_END|'))
            self.assertTrue(any(s.startswith('SCORE_ROW|1|bob|1|0|') for s in seen), seen)
            self.assertTrue(any(s.startswith('SCORE_ROW|2|alice|1|20|') for s in seen), seen)

            # 3. Cancel a running infinite loop.
            contest.stdin.write(f'SUBMIT|carol|sum-01|c|{loop_src}\n'.encode())
            contest.stdin.flush()
            seen = wait_contest(lambda s, _: s.startswith('SUB_STATUS|') and '|carol|' in s)
            carol_id = [s for s in seen if s.startswith('SUB_STATUS|') and '|carol|' in s][-1].split('|')[1]
            req = 'b' * 32
            contest.stdin.write(f'CANCEL|{carol_id}|{req}\n'.encode())
            contest.stdin.flush()
            wait_contest(lambda s, _: s == f'CANCEL_ACK|{carol_id}|{req}|ACCEPTED')
            checker.stdin.write(f'CANCEL|{carol_id}|{req}\n'.encode())
            checker.stdin.flush()
            runner.stdin.write(f'CANCEL|{carol_id}|{req}\n'.encode())
            runner.stdin.flush()

            # Wait for Runner CLEANUP CLEANED
            end = time.monotonic() + 10
            cleaned = False
            while time.monotonic() < end and not cleaned:
                for ln in r_out.drain(0.05):
                    if ln.startswith(f'CLEANUP|{carol_id}|') and '|CLEANED|' in ln:
                        cleaned = True
            self.assertTrue(cleaned)

            # 4. AT-08: Wait past 4000ms deadline -> Late submission.
            time.sleep(4.2)
            contest.stdin.write(f'SUBMIT|dave|sum-01|c|{ac_src}\n'.encode())
            contest.stdin.flush()
            seen = wait_contest(lambda s, _: '|dave|sum-01|c|Late|' in s)
            self.assertTrue(any('|dave|sum-01|c|Late|' in s for s in seen))

            # 5. AT-10: SIGINT shutdown.
            for p in (contest, checker, runner):
                p.send_signal(signal.SIGINT)
            for p in (contest, checker, runner):
                self.assertEqual(p.wait(timeout=10), 0)
        finally:
            for p in (contest, checker, runner):
                if p.poll() is None:
                    p.kill()
                    p.wait()

    def check_peer_failure(self, role):
        runner, checker, contest, r_out, c_out, k_out = self.start_services(30000, 10000)
        for reader in (r_out, c_out, k_out):
            wait_for(lambda: f'READY|{SESSION}' in reader.drain(), 'service READY')
        contest.stdin.write(f'START|{SESSION}\n'.encode())
        source = self.write_src('active.c', ACTIVE_C)
        contest.stdin.write(f'SUBMIT|failure|sum-01|c|{source}\n'.encode())
        contest.stdin.flush()

        def started_output():
            for path in (ROOT / 'run').glob('*/output-*'):
                try:
                    if path.read_bytes() == b'active':
                        return path
                except FileNotFoundError:
                    continue
            return None

        sid = wait_for(started_output, 'running test output').parent.name
        victim, survivors = (runner, (checker, contest)) if role == 'runner' else (checker, (runner, contest))
        victim.kill()
        victim.wait(timeout=5)
        # This harness plays the supervisor for the service-level fault test.
        notice = f'SERVICE_DOWN|{SESSION}|{role}|exit\n'.encode()
        for proc in survivors:
            proc.stdin.write(notice)
            proc.stdin.flush()

        statuses, checker_lines = [], []
        expected = ('Judged', 'IE') if role == 'runner' else ('Interrupted', '-')

        def terminal_status():
            checker_lines.extend(c_out.drain(0.02))
            for line in k_out.drain(0.05):
                parts = line.split('|')
                if parts[:2] == ['SUB_STATUS', sid] and len(parts) == 8:
                    statuses.append(tuple(parts[5:7]))
            return any(state == expected[0] for state, _ in statuses)

        wait_for(terminal_status, expected[0])
        for _ in range(3):
            terminal_status()
        terminal = [entry for entry in statuses if entry[0] in ('Interrupted', 'Judged', 'Cancelled')]
        self.assertEqual(terminal, [expected], statuses)
        if role == 'runner':
            self.assertTrue(any(line.startswith(f'VERDICT|{sid}|IE|') for line in checker_lines), checker_lines)
        contest.stdin.write(f'SUBMIT|after-down|sum-01|c|{source}\n'.encode())
        contest.stdin.flush()
        rejected = wait_for(
            lambda: next((line.split('|') for line in k_out.drain()
                          if line.startswith('SUB_STATUS|') and '|after-down|' in line), None),
            'submission rejection after peer exit',
        )
        self.assertEqual(rejected[5:7], ['Interrupted', '-'])
        self.assertFalse((ROOT / 'stage' / rejected[1]).exists())
        self.assertTrue(all(proc.poll() is None for proc in survivors))
        for proc in survivors:
            proc.send_signal(signal.SIGINT)
        for proc in survivors:
            self.assertEqual(proc.wait(timeout=10), 0)

    def test_runner_failure_during_evaluation(self):
        self.check_peer_failure('runner')

    def test_checker_failure_during_evaluation(self):
        self.check_peer_failure('checker')

    def test_gui_coordinated_shutdown(self):
        if not GUI or not os.path.exists(GUI):
            self.skipTest('sharunner-gui not provided')
        env = os.environ.copy()
        env['QT_QPA_PLATFORM'] = 'offscreen'
        env['SHARUNNER_RUNNER'] = RUNNER
        env['SHARUNNER_CHECKER'] = CHECKER
        env['SHARUNNER_COMPARE'] = COMPARE
        env['SHARUNNER_CONTEST'] = CONTEST
        env['SHARUNNER_SCORE'] = SCORE
        env['XDG_DATA_HOME'] = str(self.srcs / 'data')

        gui = subprocess.Popen([GUI, str(self.problems)], env=env,
                               stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        try:
            wait_for(lambda: all((ROOT / f).is_fifo() for f in FIFOS), 'session FIFOs')
            self.owned_root = True
            wait_for(lambda: (ROOT / 'tests' / 'sum-01' / '1.in').is_file(), 'Checker test files')
            # Inventory publication does not imply that Runner opened its input.
            wait_for(lambda: runner_holds_submission_fifo(gui.pid), 'Runner submission FIFO reader')
            # Drive a real submission while Qt owns startup and shutdown of all services.
            sid = 'd' * 32
            staged = ROOT / 'stage' / sid
            staged.mkdir(parents=True)
            source = staged / 'active.c'
            source.write_text(ACTIVE_C)
            (staged / 'manifest').write_text('sum-01\n')
            fd = os.open(ROOT / FIFOS[0], os.O_WRONLY | os.O_NONBLOCK)
            try:
                frame = f'SUB|{sid}|c|{source}|10000|262144\n'.encode()
                self.assertEqual(os.write(fd, frame), len(frame))
            finally:
                os.close(fd)
            output = ROOT / 'run' / sid / 'output-1'
            try:
                wait_for(lambda: output.exists() and output.read_bytes() == b'active', 'active judged program')
            except AssertionError as exc:
                artifacts = sorted(str(path.relative_to(ROOT)) for path in (ROOT / 'run' / sid).glob('*'))
                raise AssertionError(f'{exc}; GUI exit={gui.poll()}, children={process_children(gui.pid)}, '
                                     f'Runner FIFO open={runner_holds_submission_fifo(gui.pid)}, '
                                     f'job artifacts={artifacts}') from exc
            managed = descendants(gui.pid)
            self.assertGreaterEqual(len(managed), 4)

            gui.send_signal(signal.SIGINT)
            rc = gui.wait(timeout=10)
            self.assertEqual(rc, 0, gui.stderr.read().decode(errors='replace'))
            self.assertFalse(ROOT.exists(), f'{ROOT} still exists after GUI shutdown')
            self.assertEqual(len(list((self.srcs / 'data').rglob('standings-*.txt'))), 1)
            self.assertFalse({pid for pid in managed if Path(f'/proc/{pid}').exists()})
        finally:
            if gui.poll() is None:
                gui.send_signal(signal.SIGINT)
                try:
                    gui.wait(timeout=10)
                except subprocess.TimeoutExpired:
                    gui.kill()
                    gui.wait(timeout=5)
            gui.stdout.close()
            gui.stderr.close()


if __name__ == '__main__':
    unittest.main(verbosity=2)
