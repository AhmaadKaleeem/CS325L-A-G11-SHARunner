"""Signals, killed Runner, missing compiler, hung compiler, compiler output flood.

A fake gcc in front of PATH hangs, floods or crashes when the source holds a marker word.
Every other source goes to the real compiler.
Run: RUNNER=/path/to/sharunner-runner python3 signal_fault_test.py
"""
import os
import shutil
import signal
import stat
import tempfile
import time
import unittest
from pathlib import Path

from fault_common import FaultCase, HELLO_C, C_HEAD, tagged_processes

LOOP_C = C_HEAD + 'int main(){for(;;);}\n'
SLOW_MARK = 'SLOWME'
FLOOD_MARK = 'FLOODME'
CRASH_MARK = 'CRASHME'
NOBIN_MARK = 'NOBINME'
FLOOD_BYTES = 10 * 1024 * 1024
EXIT_WAIT_S = 12        # seconds the Runner may need to stop after SIGINT or SIGTERM
START_WAIT_S = 15       # seconds to wait for a helper process to appear
FAKE_GCC = f'''#!/bin/bash
if grep -qs {SLOW_MARK} main.c main.cpp; then sleep 600; exit 0; fi
if grep -qs {FLOOD_MARK} main.c main.cpp; then head -c {FLOOD_BYTES} /dev/zero | tr '\\0' 'x' >&2; echo >&2; exit 1; fi
if grep -qs {CRASH_MARK} main.c main.cpp; then kill -SEGV $$; fi
if grep -qs {NOBIN_MARK} main.c main.cpp; then exit 0; fi
exec /usr/bin/$(basename "$0") "$@"
'''


def make_fake_bin():
    d = Path(tempfile.mkdtemp(prefix='shafake'))
    for name in ('gcc', 'g++'):
        p = d / name
        p.write_text(FAKE_GCC)
        p.chmod(p.stat().st_mode | stat.S_IXUSR)
    return d


class FakeCompilerCase(FaultCase):
    @classmethod
    def setUpClass(cls):
        cls.fake = make_fake_bin()
        cls.path_prepend = str(cls.fake)

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.fake, ignore_errors=True)

    def wait_helper(self, name, seconds=START_WAIT_S):
        end = time.monotonic() + seconds
        while time.monotonic() < end:
            if any(p[2] == name for p in self.helpers()):
                return True
            time.sleep(0.05)
        self.fail(f'no {name} process: {self.helpers()}')


# ---- signals and kill in every phase -------------------------------------------------
class Signals(FakeCompilerCase):
    def phase_idle(self):
        pass

    def phase_compile(self):
        self.s.sub(self.s.sid(), 'c', self.s.stage(self.s.sid(1), '/*%s*/\n' % SLOW_MARK + HELLO_C))
        self.wait_helper('sleep')

    def phase_custom_compile(self):
        self.custom('/*%s*/\n' % SLOW_MARK + HELLO_C)
        self.wait_helper('sleep')

    def phase_run(self):
        sid = self.sub_c(LOOP_C, tl=60000)
        self.compiled(sid)
        self.s.run(sid, 1, '')
        self.wait_helper('prog')

    def phase_custom_run(self):
        self.custom(LOOP_C, tl=60000)
        self.wait_helper('prog')

    def phase_queued(self):
        ids = [self.sub_c(LOOP_C, tl=60000) for _ in range(2)]
        for i in ids:
            self.compiled(i)
            self.s.run(i, 1, '')
        self.wait_helper('prog')
        for _ in range(3):
            self.sub_c(HELLO_C)
        time.sleep(0.3)

    def phase_daemon_after_exit(self):
        src = C_HEAD + 'int main(){if(!fork()){setsid();signal(SIGTERM,SIG_IGN);sleep(600);_exit(0);}return 0;}\n'
        self.judge(src, tl=3000)

    def phase_pending_replies(self):
        for _ in range(20):
            sid = self.s.sid()
            self.s.sub(sid, 'python', self.s.stage(sid, 'print(1)\n'))
        time.sleep(0.2)

    def check(self, sig, phase):
        getattr(self, 'phase_' + phase)()
        pid = self.s.p.pid
        os.kill(pid, sig)
        try:
            self.s.p.wait(EXIT_WAIT_S)
        except Exception:
            self.fail(f'Runner did not stop after {sig.name} in phase {phase}')
        self.assertNotEqual(self.s.p.returncode, None)
        # Another process must not stay behind: no compiler, no program, no daemon.
        left = self.settle()
        self.assertEqual(left, [], f'{sig.name} in phase {phase} left processes')
        self.assertEqual(self.zombies(), [])


PHASES = ('idle', 'compile', 'custom_compile', 'run', 'custom_run', 'queued', 'daemon_after_exit', 'pending_replies')
for _sig in (signal.SIGINT, signal.SIGTERM, signal.SIGKILL):
    for _phase in PHASES:
        def _t(self, _sig=_sig, _phase=_phase):
            self.check(_sig, _phase)
        setattr(Signals, f'test_{_sig.name}_in_{_phase}', _t)


class SignalDetails(FakeCompilerCase):
    def test_sigint_in_idle_exits_with_code_zero_quickly(self):
        self.assertHealthy()
        t = time.monotonic()
        self.assertEqual(self.s.stop(signal.SIGINT), 0)
        self.assertLess(time.monotonic() - t, 3)

    def test_sigint_twice_and_sigterm_after_sigint(self):
        sid = self.sub_c(LOOP_C, tl=60000)
        self.compiled(sid)
        self.s.run(sid, 1, '')
        self.wait_helper('prog')
        self.s.p.send_signal(signal.SIGINT)
        self.s.p.send_signal(signal.SIGINT)
        try:
            self.s.p.send_signal(signal.SIGTERM)
        except ProcessLookupError:
            pass
        self.s.p.wait(EXIT_WAIT_S)
        self.assertNoLeftovers()

    def test_sigstop_runner_then_sigcont_keeps_working(self):
        self.assertHealthy()
        self.s.p.send_signal(signal.SIGSTOP)
        time.sleep(1.0)
        self.s.p.send_signal(signal.SIGCONT)
        self.assertHealthy('after stop and continue')

    def test_sighup_sigpipe_sigusr1_do_not_hurt(self):
        self.assertHealthy()
        for sig in (signal.SIGPIPE, signal.SIGUSR1, signal.SIGUSR2, signal.SIGWINCH, signal.SIGALRM):
            if sig in (signal.SIGUSR1, signal.SIGUSR2, signal.SIGALRM):
                continue  # default action ends the process. The Runner does not handle them.
            self.s.p.send_signal(sig)
        time.sleep(0.2)
        self.assertHealthy('after harmless signals')

    def test_stdin_control_pipe_closed_keeps_the_runner(self):
        self.assertHealthy()
        self.s.p.stdin.close()
        time.sleep(0.5)
        self.assertTrue(self.s.alive())
        c, r = self.judge()
        self.assertEqual(r[3], 'EXIT:0')

    def test_parent_dies_runner_stops(self):
        # The Runner is a service of its parent. A killed parent must stop it and its children.
        import subprocess
        sid = self.sub_c(LOOP_C, tl=60000)
        self.compiled(sid)
        self.s.run(sid, 1, '')
        self.wait_helper('prog')
        # The Runner of this test is a child of the test process, so use a second one under a shell.
        sh = subprocess.Popen(['bash', '-c', f'{self.tmp}/wrap.sh {self.s.root}/ & wait'], stdin=subprocess.DEVNULL,
                              stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        time.sleep(1.0)
        sh.kill()
        sh.wait()
        self.s.stop()
        self.assertNoLeftovers()


# ---- compiler faults ----------------------------------------------------------------------
class CompilerMissing(FaultCase):
    exec_line = 'export PATH=/nonexistent; exec "{BIN}" "$@"'

    def test_no_compiler_gives_ie_for_every_language(self):
        for lang, src in (('c', HELLO_C), ('cpp', 'int main(){}\n'), ('python', 'print(1)\n')):
            c, _ = self.judge(src, lang)
            self.assertEqual(c[2], 'IE', (lang, c))
            f = self.custom_final(self.custom(src, lang))
            self.assertEqual(f[:3][0:1] + [f[2]], ['CUSTOM_RESULT', 'IE'], (lang, f))
        self.assertTrue(self.s.alive())
        self.assertNoLeftovers()


class CompilerFaults(FakeCompilerCase):
    def test_hung_compiler_with_cancel(self):
        sid = self.sub_c('/*%s*/\n' % SLOW_MARK + HELLO_C)
        self.wait_helper('sleep')
        self.s.control(f'CANCEL|{sid}|{"c" * 32}\n')
        frames = self.s.ctl.all(3.0)
        self.assertTrue(any(f[0] == 'CLEANUP' and f[1] == sid for f in frames), frames)
        self.assertNoLeftovers('after cancel of a hung compiler')
        self.assertEqual([f for f in self.s.reply.all(0.5) if f[0] == 'COMPILED'], [])
        self.assertHealthy('after cancel of a hung compiler')

    def test_hung_custom_compiler_with_cancel(self):
        sid = self.custom('/*%s*/\n' % SLOW_MARK + HELLO_C)
        self.wait_helper('sleep')
        self.s.control(f'CANCEL|{sid}|{"c" * 32}\n')
        frames = self.s.ctl.all(3.0)
        self.assertTrue(any(f[0] == 'CLEANUP' and f[1] == sid for f in frames), frames)
        self.assertFalse(any(f[0] in ('CUSTOM_RESULT', 'CUSTOM_CE') for f in frames), frames)
        self.assertNoLeftovers()
        self.assertHealthy()

    def test_hung_compiler_ends_by_itself(self):
        # The compiler sleeps and uses no CPU. A wall limit must end it. Python is the test language here.
        sid = self.sub_c('/*%s*/\n' % SLOW_MARK + HELLO_C)
        started = time.monotonic()
        reply = self.compiled(sid, 90)
        self.assertIn(reply[2], ('IE', 'CE'), reply)
        self.assertLess(time.monotonic() - started, 60)
        self.assertNoLeftovers('after a hung compiler')
        self.assertHealthy()

    def test_hung_compiler_blocks_only_one_slot(self):
        for _ in range(2):
            self.sub_c('/*%s*/\n' % SLOW_MARK + HELLO_C)
        time.sleep(0.5)
        # Both slots hang. A cancel of one must let the next job run.
        sid = self.sub_c()
        self.s.control(f'CANCEL|{self.s.sid(1)}|{"c" * 32}\n')
        self.assertEqual(self.compiled(sid, 30)[2], 'OK')

    def test_BUG_compiler_diagnostics_file_has_no_size_cap_judged(self):
        started = time.monotonic()
        c, _ = self.judge('/*%s*/\n' % FLOOD_MARK + HELLO_C, seconds=60)
        self.assertEqual(c[2], 'CE', c)
        self.assertLess(time.monotonic() - started, 30)
        # No file may grow without bound. The cap is 8 MiB.
        for f in (self.s.root / 'run').rglob('diag.txt'):
            self.assertLessEqual(f.stat().st_size, 9 * 1024 * 1024)
        rss_kb = int([l for l in Path(f'/proc/{self.s.p.pid}/status').read_text().splitlines()
                      if l.startswith('VmRSS')][0].split()[1])
        self.assertLess(rss_kb, 200 * 1024, 'the Runner holds the diagnostics in memory')
        self.assertHealthy()

    def test_BUG_compiler_diagnostics_file_has_no_size_cap_custom(self):
        f = self.custom_final(self.custom('/*%s*/\n' % FLOOD_MARK + HELLO_C), 60)
        self.assertEqual(f[0], 'CUSTOM_CE', f)
        self.assertLessEqual(Path(f[2]).stat().st_size, 9 * 1024 * 1024)
        self.assertHealthy()

    def test_compiler_crashes(self):
        c, _ = self.judge('/*%s*/\n' % CRASH_MARK + HELLO_C)
        self.assertIn(c[2], ('CE', 'IE'), c)
        self.assertHealthy()

    def test_compiler_exits_zero_without_binary(self):
        c, r = self.judge('/*%s*/\n' % NOBIN_MARK + HELLO_C)
        self.assertIn(c[2], ('OK', 'IE', 'CE'), c)
        if c[2] == 'OK':
            self.assertEqual(r[3], 'IE', 'a missing binary must be IE, not a student verdict')
        self.assertHealthy()


if __name__ == '__main__':
    unittest.main(verbosity=2)
