"""M3 adversarial tests: SIGCHLD with SA_NOCLDSTOP, the self-pipe and the SIGINT stop.
Run: RUNNER=/path/to/sharunner-runner python3 m3m4_signals_test.py
"""
import os, signal, subprocess, sys, time, unittest
from pathlib import Path
sys.path.insert(0, os.path.dirname(__file__))
from m3m4_common import C, RunnerCase, Session, children_of, leftovers  # noqa: E402

SLOW_COMPILE = ('template<int N> struct F { static constexpr long v = F<N-1>::v + F<N-2>::v % 7 + 1; };\n'
                'template<> struct F<0> { static constexpr long v = 1; };\ntemplate<> struct F<1> { static constexpr long v = 1; };\n'
                'int main(){ return (int)(F<900>::v & 1); }\n')
TERM_DEAF = C + 'int main(){ signal(SIGTERM, SIG_IGN); for(;;) pause(); }'


class Chld(RunnerCase, unittest.TestCase):
    def test_many_children_exit_at_once_are_each_reaped_once(self):
        # One byte in the pipe can stand for 200 exits. Every status must still be collected.
        src = C + ('int main(){ for (int i = 0; i < 200; ++i) if (fork() == 0) _exit(0);'
                   ' int s; while (wait(&s) > 0); puts("ok"); return 0; }')
        f, _ = self.judge(src, 'c', 2000, 262144)
        self.assertEqual(f[3], 'EXIT:0', f)
        time.sleep(0.3)
        self.assertEqual(self.zombie_children(), [])

    def test_many_parallel_jobs_each_get_one_result(self):
        sid = self.build(C + 'int main(){ return 0; }')
        for k in range(1, 61): self.session.run(sid, k, '')
        got = self.results(60, 60)
        self.assertTrue(all(v[0][3] == 'EXIT:0' for v in got.values()))
        self.assertTrue(self.session.alive())
        self.assertEqual(self.zombie_children(), [])
        self.assertEqual([f for f in self.session.reply.all(0.5) if f[0] == 'RES'], [])

    def test_spurious_sigchld_storm_is_harmless(self):
        for _ in range(500): self.session.p.send_signal(signal.SIGCHLD)
        time.sleep(0.2)
        self.assertTrue(self.session.alive())
        f, _ = self.judge(C + 'int main(){ return 3; }')
        self.assertEqual(f[3], 'EXIT:3', f)

    def test_sigchld_flood_during_run_keeps_deadline(self):
        sid = self.build(C + 'int main(){ volatile unsigned n=0; for(;;) ++n; }')
        t0 = time.monotonic(); self.session.run(sid, 1, '')
        while time.monotonic() - t0 < 0.9:
            self.session.p.send_signal(signal.SIGCHLD); time.sleep(0.001)
        f, t = self.results(1)['1']
        self.assertEqual(f[3], 'TLE', f)
        self.assertTrue(1.0 <= t - t0 < 1.4, t - t0)

    def test_stopped_child_does_not_wake_or_hang(self):
        # SA_NOCLDSTOP: a stopped child sends no SIGCHLD. The wall deadline must still end it.
        # The program is init of its PID namespace and ignores SIGSTOP. A child stops itself instead.
        f, e = self.judge(C + 'int main(){ if (fork()==0) { raise(SIGSTOP); _exit(0);} wait(NULL); return 0; }', 'c', 500)
        # The tracer passes a user SIGSTOP on and resumes the child. Either verdict is acceptable. A hang is not.
        self.assertIn(f[3], ('TLE', 'EXIT:0'), f)
        self.assertLess(e, 3.2)
        self.assertEqual(self.zombie_children(), [])

    def test_helper_killed_during_run(self):
        sid = self.build(C + 'int main(){ sleep(30); return 0; }')
        self.session.run(sid, 1, '')
        time.sleep(0.6)
        helpers = [c for c in children_of(self.pid()) if c[1] == self.pid()]
        self.assertTrue(helpers, 'no helper child')
        for h in helpers: os.kill(h[0], signal.SIGKILL)
        end = time.monotonic() + 8
        while time.monotonic() < end and self.session.alive():
            time.sleep(0.1)
            if any(f[0] == 'RES' for f in self.session.reply.all(0.05)): break
        time.sleep(1)
        # The judged program must not outlive its helper.
        self.assertEqual([l for l in leftovers() if str(self.session.root) in l[3] and l[1] != 'Z'], [])
        self.assertEqual(self.zombie_children(), [])


class Sigint(RunnerCase, unittest.TestCase):
    def stop_and_check(self, limit=3.0):
        t0 = time.monotonic()
        self.session.p.send_signal(signal.SIGINT)
        rc = self.session.p.wait(10)
        self.assertLess(time.monotonic() - t0, limit)
        time.sleep(0.2)
        self.assertEqual([l for l in leftovers() if str(self.session.root) in l[3]], [])
        for n in ('contest_to_runner', 'checker_to_runner', 'runner_to_checker'):
            self.assertTrue((self.session.root / (n + '.fifo')).exists())
        return rc

    def test_idle(self):
        time.sleep(0.3)
        self.assertEqual(self.stop_and_check(1.0), 0)

    def test_immediately_after_start(self):
        end = time.monotonic() + 5
        while 'sha-dispatch' not in self.threads().values() and time.monotonic() < end: time.sleep(0.001)
        self.assertEqual(self.stop_and_check(2.0), 0)

    def test_during_compile(self):
        sid = self.session.sid()
        self.session.sub(sid, 'cpp', self.session.stage(sid, SLOW_COMPILE), 1000, 262144)
        time.sleep(0.5)
        self.assertEqual(self.stop_and_check(3.0), 0)

    def test_during_run_with_term_deaf_program(self):
        sid = self.build(TERM_DEAF)
        self.session.run(sid, 1, ''); self.session.run(sid, 2, ''); self.session.run(sid, 3, '')
        time.sleep(0.6)
        self.assertEqual(self.stop_and_check(2.0), 0)
        self.assertEqual([f for f in self.session.reply.all(0.2) if f[0] == 'RES'], [])

    def test_during_run_with_escaping_descendants(self):
        src = C + 'int main(){ signal(SIGTERM, SIG_IGN); for (int i=0;i<8;++i) if (fork()==0){ setsid(); signal(SIGTERM, SIG_IGN); for(;;) pause(); } for(;;) pause(); }'
        sid = self.build(src, 'c', 1000, 262144)
        self.session.run(sid, 1, ''); time.sleep(0.6)
        self.assertEqual(self.stop_and_check(2.5), 0)

    def test_repeated_sigint_burst(self):
        sid = self.build(TERM_DEAF)
        self.session.run(sid, 1, ''); time.sleep(0.5)
        for _ in range(20):
            try: self.session.p.send_signal(signal.SIGINT)
            except ProcessLookupError: break
            time.sleep(0.01)
        self.assertEqual(self.session.p.wait(10), 0)
        time.sleep(0.2)
        self.assertEqual([l for l in leftovers() if str(self.session.root) in l[3]], [])

    def test_sigint_with_blocked_inherited_mask(self):
        # A launcher can block SIGINT and SIGCHLD. The Runner must still stop.
        old = signal.pthread_sigmask(signal.SIG_BLOCK, {signal.SIGINT, signal.SIGCHLD})
        try: s = Session()
        finally: signal.pthread_sigmask(signal.SIG_SETMASK, old)
        self.addCleanup(s.stop)
        time.sleep(0.3)
        self.assertEqual(s.stop(), 0)

    def test_sigint_in_chunks_of_traffic(self):
        # SIGINT while the poll loop is busy with a flood of frames.
        sid = self.build(C + 'int main(){ return 0; }')
        for k in range(1, 200): self.session.run(sid, k, '')
        time.sleep(0.05)
        self.assertEqual(self.stop_and_check(5.0), 0)


if __name__ == '__main__':
    unittest.main(verbosity=2)
