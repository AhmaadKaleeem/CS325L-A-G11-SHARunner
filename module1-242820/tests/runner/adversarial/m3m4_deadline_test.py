"""M4 adversarial tests: elapsed-time (wall) deadline of the monitor, 2 * limit + 1 s.
Run: RUNNER=/path/to/sharunner-runner python3 m3m4_deadline_test.py
"""
import os, sys, time, unittest
sys.path.insert(0, os.path.dirname(__file__))
from m3m4_common import C, RunnerCase  # noqa: E402


class Deadline(RunnerCase, unittest.TestCase):
    def test_wall_deadline_scales_with_limit(self):
        f, e = self.judge(C + 'int main(){ sleep(60); }', 'c', 500)
        self.assertEqual(f[3], 'TLE', f)
        self.assertTrue(1.95 <= e <= 2.6, e)  # 2 * 500 ms + 1 s

    def test_program_ending_before_wall_deadline_is_not_tle(self):
        f, e = self.judge(C + 'int main(){ usleep(1700000); return 0; }', 'c', 500)
        self.assertEqual(f[3], 'EXIT:0', f)

    def test_two_slots_have_independent_deadlines(self):
        a = self.build(C + 'int main(){ sleep(60); }', 'c', 500)
        b = self.build(C + 'int main(){ sleep(60); }', 'c', 1000)
        t0 = time.monotonic()
        self.session.run(a, 1, ''); self.session.run(b, 2, '')
        got = {}
        end = t0 + 10
        while len(got) < 2 and time.monotonic() < end:
            f = self.session.reply.frame(1)
            if f and f[0] == 'RES': got[f[1]] = (f, time.monotonic() - t0)
        self.assertEqual(len(got), 2, got)
        self.assertEqual(got[a][0][3], 'TLE'); self.assertEqual(got[b][0][3], 'TLE')
        self.assertTrue(1.9 <= got[a][1] <= 2.7, got[a][1])
        self.assertTrue(2.9 <= got[b][1] <= 3.7, got[b][1])

    def test_term_deaf_sleeper_dies_after_grace(self):
        f, e = self.judge(C + 'int main(){ signal(SIGTERM, SIG_IGN); for(;;) sleep(1); }', 'c', 500)
        self.assertEqual(f[3], 'TLE', f)
        self.assertTrue(1.95 <= e <= 3.2, e)
        time.sleep(0.2)
        self.assertEqual(self.zombie_children(), [])

    def test_cpu_deadline_with_blocked_sibling(self):
        src = C + 'int main(){ if (fork()==0) { sleep(60); _exit(0);} volatile unsigned n=0; for(;;) ++n; }'
        f, e = self.judge(src, 'c', 500)
        self.assertEqual(f[3], 'TLE', f)
        self.assertLess(e, 1.3)

    def test_deadline_does_not_fire_after_slot_reuse(self):
        # A fast TLE on a slot must not leave an expiry that kills the next job on that slot.
        for _ in range(3):
            f, _ = self.judge(C + 'int main(){ volatile unsigned n=0; for(;;) ++n; }', 'c', 300)
            self.assertEqual(f[3], 'TLE', f)
        f, _ = self.judge(C + 'int main(){ usleep(200000); return 0; }', 'c', 300)
        self.assertEqual(f[3], 'EXIT:0', f)

    def test_kill_by_deadline_wins_over_late_exit_race(self):
        # Program exits close to the deadline. Result must be one RES, not zero or two.
        sid = self.build(C + 'int main(){ usleep(1990000); return 0; }', 'c', 500)
        self.session.run(sid, 1, '')
        got = self.results(1, 10)
        self.assertIn(got['1'][0][3], ('TLE', 'EXIT:0'))
        self.assertEqual([f for f in self.session.reply.all(0.7) if f[0] == 'RES'], [])


if __name__ == '__main__':
    unittest.main(verbosity=2)
