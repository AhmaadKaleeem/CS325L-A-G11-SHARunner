"""Tests for the time and memory verdicts and for the life of the Runner.

F8: a program that the kernel denies memory, and then fails, gets MLE and not a runtime error.
F9: a slow machine must not give a false TLE. CPU time decides TLE for programs that compute.
    A program that only sleeps is stopped at the elapsed-time limit, wall_limit_ms() = 2 * limit + 1 s.
F12: a Runner whose parent process has ended stops by itself.
Run: RUNNER=/path/to/runner python3 limits_test.py
"""
import os
import signal
import subprocess
import sys
import tempfile
import time
import unittest
from pathlib import Path

sys.path.insert(0, os.path.dirname(__file__))
from harness import BIN, Session, leftovers  # noqa: E402

C = '#define _GNU_SOURCE\n#include <stdio.h>\n#include <stdlib.h>\n#include <string.h>\n#include <time.h>\n#include <unistd.h>\n#include <sys/wait.h>\n'
GIB8 = '(8UL << 30)'


class Verdicts(unittest.TestCase):
    def setUp(self):
        self.session = Session()
        self.addCleanup(self.finish)

    def finish(self):
        self.session.stop()
        for left in leftovers():
            if str(self.session.root) in left[3]:
                os.kill(int(left[0]), signal.SIGKILL)

    def judge(self, source, lang='c', tl=1000, ml=65536, seconds=15):
        """Compile and run one program. Return the RES frame and the elapsed seconds."""
        s = self.session
        sid, reply = s.compile(source, lang, tl, ml)
        self.assertEqual(reply[2], 'OK', reply)
        started = time.monotonic()
        s.run(sid, 1, '')
        deadline = time.monotonic() + seconds
        while time.monotonic() < deadline:
            frame = s.reply.frame(max(0.1, deadline - time.monotonic()))
            if frame and frame[0] == 'RES':
                self.assertTrue(s.alive())
                return frame, time.monotonic() - started
        self.fail('no RES frame')

    # F8 -------------------------------------------------------------
    def test_failed_malloc_then_crash_is_mle(self):
        frame, _ = self.judge(C + f'int main(){{ volatile size_t n = {GIB8}; char* p = malloc(n); if (!p) *(volatile int*)0 = 1; p[n - 1] = 1; return p[n - 1] - 1; }}')
        self.assertEqual(frame[3], 'MLE', frame)

    def test_bad_alloc_is_mle(self):
        frame, _ = self.judge('#include <vector>\nint main(){ volatile size_t n = 8UL << 30; std::vector<char> v(n); v[n - 1] = 1; return v[n - 1] - 1; }', 'cpp')
        self.assertEqual(frame[3], 'MLE', frame)

    def test_memory_error_is_mle(self):
        frame, _ = self.judge('x = bytearray(8 << 30)\n', 'python')
        self.assertEqual(frame[3], 'MLE', frame)

    def test_handled_failure_is_not_mle(self):
        frame, _ = self.judge(C + f'int main(){{ volatile size_t n = {GIB8}; char* p = malloc(n); if (!p) {{ puts("no"); return 0; }} p[n - 1] = 1; return p[n - 1] - 1; }}')
        self.assertEqual(frame[3], 'EXIT:0', frame)

    def test_large_blocks_in_threads_and_children_work(self):
        # The memory check traces large requests of every process and thread of the program.
        source = ('import os, threading\n'
                  'def grab(): bytearray(32 << 20)\n'
                  'threads = [threading.Thread(target=grab) for _ in range(4)]\n'
                  '[t.start() for t in threads]\n[t.join() for t in threads]\n'
                  'pid = os.fork()\n'
                  'if pid == 0:\n    grab()\n    os._exit(0)\n'
                  'os.waitpid(pid, 0)\n')
        frame, _ = self.judge(source, 'python', 2000, 262144)
        self.assertEqual(frame[3], 'EXIT:0', frame)

    def test_signal_semantics_are_normal_under_the_check(self):
        frame, _ = self.judge(C + 'int main(){ char* p = malloc(4 << 20); memset(p, 1, 4 << 20); abort(); }', 'c', 1000, 262144)
        self.assertEqual(frame[3], 'SIG:6', frame)

    # F9 -------------------------------------------------------------
    def test_sleep_longer_than_cpu_limit_is_not_tle(self):
        frame, elapsed = self.judge(C + 'int main(){ sleep(2); puts("done"); return 0; }')
        self.assertEqual(frame[3], 'EXIT:0', frame)
        self.assertGreater(elapsed, 1.9)

    def test_blocked_program_stops_at_the_elapsed_limit(self):
        frame, elapsed = self.judge(C + 'int main(){ sleep(60); return 0; }')
        self.assertEqual(frame[3], 'TLE', frame)
        self.assertTrue(2.8 <= elapsed <= 4.0, elapsed)  # 2 * 1000 ms + 1000 ms
        self.assertLess(int(frame[4]), 300)

    def test_busy_loop_stops_at_the_cpu_limit(self):
        frame, elapsed = self.judge(C + 'int main(){ volatile unsigned n = 0; for (;;) ++n; }')
        self.assertEqual(frame[3], 'TLE', frame)
        self.assertTrue(1.0 <= elapsed <= 1.3, elapsed)
        self.assertGreaterEqual(int(frame[4]), 950)

    def test_child_processes_count_toward_the_cpu_limit(self):
        source = C + ('int main(){ for (int i = 0; i < 2; ++i) if (fork() == 0) { volatile unsigned n = 0; for (;;) ++n; }'
                      ' int s; wait(&s); return 0; }')
        frame, elapsed = self.judge(source, 'c', 1000, 65536)
        self.assertEqual(frame[3], 'TLE', frame)
        self.assertLess(elapsed, 2.0)

    def test_busy_machine_does_not_cause_tle(self):
        burn = C + ('int main(){ while (clock() < CLOCKS_PER_SEC * 6 / 10) {} puts("ok"); return 0; }')
        load = [subprocess.Popen([sys.executable, '-c', 'while True: pass']) for _ in range(2 * (os.cpu_count() or 4))]
        try:
            frame, _ = self.judge(burn, 'c', 1000, 65536, 30)
        finally:
            for process in load:
                process.kill()
                process.wait()
        self.assertEqual(frame[3], 'EXIT:0', frame)


class Orphan(unittest.TestCase):
    def test_runner_stops_when_its_parent_process_ends(self):
        with tempfile.TemporaryDirectory(prefix='shaorphan') as root:
            os.chmod(root, 0o700)
            for name in ('contest_to_runner', 'checker_to_runner', 'runner_to_checker'):
                os.mkfifo(Path(root) / f'{name}.fifo', 0o600)
            # The launcher starts the Runner from a thread. The thread ends first. The Runner must stay.
            # Then the launcher process ends. The Runner must stop.
            launcher = ('import subprocess, sys, threading, time\n'
                        'box = []\n'
                        'def start():\n'
                        '    box.append(subprocess.Popen([sys.argv[1], sys.argv[2]], stdin=subprocess.DEVNULL,\n'
                        '        stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL))\n'
                        't = threading.Thread(target=start); t.start(); t.join()\n'
                        'print(box[0].pid, flush=True)\n'
                        'time.sleep(1.5)\n')
            started = subprocess.Popen([sys.executable, '-c', launcher, BIN, root], stdout=subprocess.PIPE, text=True)
            pid = int(started.stdout.readline())
            self.addCleanup(lambda: os.path.exists(f'/proc/{pid}') and os.kill(pid, signal.SIGKILL))
            time.sleep(0.5)
            self.assertTrue(Path(f'/proc/{pid}').exists(), 'Runner stopped when only the thread ended')
            started.wait()
            deadline = time.monotonic() + 5
            while Path(f'/proc/{pid}').exists() and time.monotonic() < deadline:
                time.sleep(0.05)
            self.assertFalse(Path(f'/proc/{pid}').exists() and
                             Path(f'/proc/{pid}/stat').read_text().rsplit(')', 1)[1].split()[0] != 'Z',
                             'Runner kept running after its parent ended')


if __name__ == '__main__':
    unittest.main(verbosity=2)
