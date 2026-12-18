"""M5 slot tests: two run slots, FIFO queue, duplicate ids, slot reuse and bursts.

Each judged program is Python. It writes its start and end wall time to its output file.
The test reads the intervals and computes the largest overlap. The overlap must never pass two.
Run: RUNNER=/path/to/runner python3 m5_slots_test.py
"""
import os
import signal
import sys
import time
import unittest

sys.path.insert(0, os.path.dirname(__file__))
from harness import Session, leftovers  # noqa: E402

MAX_ACTIVE_JOBS = 2
BURST_SUBMISSION_COUNT = 110       # 110 compile jobs + 110 run jobs = 220 jobs
JOB_SLEEP_SECONDS = 0.03
BURST_TIMEOUT_SECONDS = 240
FRAME_WAIT_SECONDS = 60
SLOW_SLEEP_SECONDS = 2.5

PROGRAM = '''\
import sys, time, os, signal
mode = sys.stdin.read().split()
sec = float(mode[1]) if len(mode) > 1 else 0.0
t0 = time.time()
time.sleep(sec)
if mode[0] == "crash":
    os.kill(os.getpid(), signal.SIGSEGV)
if mode[0] == "mle":
    b = bytearray(1 << 30)
    b[-1] = 1
if mode[0] == "tle":
    while True: pass
print(t0, time.time())
'''


def max_overlap(intervals):
    events = sorted([(a, 1) for a, _ in intervals] + [(b, -1) for _, b in intervals],
                    key=lambda e: (e[0], e[1]))
    cur = best = 0
    for _, d in events:
        cur += d
        best = max(best, cur)
    return best


class Base(unittest.TestCase):
    def setUp(self):
        self.s = Session()
        self.addCleanup(self.finish)

    def finish(self):
        self.s.stop()
        for left in leftovers():
            if str(self.s.root) in left[3]:
                try: os.kill(int(left[0]), signal.SIGKILL)
                except OSError: pass

    def submit(self, k, tl=20000, ml=262144):
        sid = self.s.sid(k)
        self.s.sub(sid, 'python', self.s.stage(sid, PROGRAM, 'job.py'), tl, ml)
        return sid

    def compiled(self, count, seconds=FRAME_WAIT_SECONDS):
        got = {}
        deadline = time.monotonic() + seconds
        while len(got) < count and time.monotonic() < deadline:
            f = self.s.reply.frame(max(0.1, deadline - time.monotonic()))
            if f and f != 'EOF' and f[0] == 'COMPILED': got[f[1]] = f[2]
        return got

    def results(self, count, seconds=FRAME_WAIT_SECONDS):
        got = []
        deadline = time.monotonic() + seconds
        while len(got) < count and time.monotonic() < deadline:
            f = self.s.reply.frame(max(0.1, deadline - time.monotonic()))
            if f == 'EOF': break
            if f and f[0] == 'RES': got.append(f)
        return got

    def run_one(self, sid, ordinal, mode, seconds=0.0):
        self.s.run(sid, ordinal, f'{mode} {seconds}\n')

    @staticmethod
    def interval(frame):
        return tuple(float(x) for x in open(frame[6]).read().split())


class Slots(Base):
    def test_never_more_than_two_active_and_fifo_in_burst(self):
        """220 jobs: overlap <= 2, both slots used, start order follows RUN order."""
        n = BURST_SUBMISSION_COUNT
        sids = [self.submit(i + 1) for i in range(n)]
        self.assertEqual(set(self.compiled(n).values()), {'OK'})
        for sid in sids: self.run_one(sid, 1, 'ok', JOB_SLEEP_SECONDS)
        res = self.results(n, BURST_TIMEOUT_SECONDS)
        self.assertEqual(len(res), n)
        self.assertTrue(all(f[3] == 'EXIT:0' for f in res), [f for f in res if f[3] != 'EXIT:0'][:3])
        iv = {f[1]: self.interval(f) for f in res}
        self.assertLessEqual(max_overlap(list(iv.values())), MAX_ACTIVE_JOBS)
        self.assertEqual(max_overlap(list(iv.values())), MAX_ACTIVE_JOBS, 'second slot never used')
        order = sorted(sids, key=lambda sid: iv[sid][0])
        # Two lanes can start in either order. A job may move at most one place.
        for want, sid in enumerate(sids):
            self.assertLessEqual(abs(order.index(sid) - want), 1, f'FIFO broken at {want}')
        self.assertTrue(self.s.alive())

    def test_same_id_runs_do_not_overlap(self):
        """Design check: tests of one submission run one at a time (next_job skips an active id)."""
        sid = self.submit(1)
        self.compiled(1)
        for k in range(1, 7): self.run_one(sid, k, 'ok', 0.15)
        res = self.results(6)
        self.assertEqual(len(res), 6)
        self.assertEqual(max_overlap([self.interval(f) for f in res]), 1,
                         'NOTE: same-id jobs overlapped')

    def test_same_id_runs_keep_order_with_other_ids_between(self):
        a, b = self.submit(1), self.submit(2)
        self.compiled(2)
        for k in (1, 2, 3): self.run_one(a, k, 'ok', 0.2)
        for k in (1, 2): self.run_one(b, k, 'ok', 0.2)
        res = self.results(5)
        self.assertEqual(len(res), 5)
        iv = {(f[1], f[2]): self.interval(f) for f in res}
        for sid in (a, b):
            ks = sorted(k for s_, k in iv if s_ == sid)
            starts = [iv[(sid, k)][0] for k in ks]
            self.assertEqual(starts, sorted(starts), f'ordinals of {sid} ran out of order')
        self.assertLessEqual(max_overlap(list(iv.values())), MAX_ACTIVE_JOBS)

    def test_duplicate_ids(self):
        sid = self.submit(1)
        for _ in range(3): self.s.sub(sid, 'python', self.s.root / 'stage' / sid / 'job.py', 20000, 262144)
        got = self.s.reply.all(3)
        self.assertEqual(len([f for f in got if f[0] == 'COMPILED']), 1, got)
        for _ in range(4): self.run_one(sid, 1, 'ok', 0.05)
        res = self.results(1)
        self.assertEqual(len(res), 1)
        extra = self.s.reply.all(1.5)
        self.assertEqual([f for f in extra if f[0] == 'RES'], [], 'duplicate RUN produced a second RES')
        self.assertTrue(self.s.alive())

    def test_slot_freed_after_crash_tle_mle_ie(self):
        """Bad endings must free the slot. Three of each, then normal jobs finish."""
        modes = {'crash': (20000, 262144), 'tle': (400, 262144), 'mle': (20000, 65536), 'ok': (20000, 262144)}
        sids = {m: [] for m in modes}
        k = 0
        for m in modes:
            for _ in range(3):
                k += 1
                sids[m].append(self.submit(k, *modes[m]))
        self.assertEqual(len(self.compiled(k)), k)
        order = []
        for i in range(3):
            for m in modes: order.append((m, sids[m][i]))
        for m, sid in order: self.run_one(sid, 1, m, 0.1)
        # IE: a RUN whose input file is a directory.
        ie_sid = sids['ok'][0]
        (self.s.root / 'tests' / 'adir').mkdir()
        self.s.wk(f'RUN|{ie_sid}|9|{self.s.root}/tests/adir\n')
        res = self.results(len(order) + 1, 90)
        by = {f[1] + f[2]: f[3] for f in res}
        self.assertEqual(len(res), len(order) + 1, res)
        for m, sid in order:
            want = {'crash': 'SIG:11', 'tle': 'TLE', 'mle': 'MLE', 'ok': 'EXIT:0'}[m]
            self.assertEqual(by[sid + '1'], want, (m, by[sid + '1']))
        self.assertEqual(by[ie_sid + '9'], 'IE')
        # The slots still work after all that.
        t = [self.submit(100 + i) for i in range(4)]
        self.compiled(4)
        for sid in t: self.run_one(sid, 1, 'ok', 0.2)
        again = self.results(4, 30)
        self.assertEqual([f[3] for f in again], ['EXIT:0'] * 4)
        self.assertEqual(max_overlap([self.interval(f) for f in again]), MAX_ACTIVE_JOBS)

    def test_no_starvation_behind_long_jobs(self):
        """A long job holds one slot. Short jobs must keep flowing through the other."""
        long_sid = self.submit(1)
        shorts = [self.submit(10 + i) for i in range(8)]
        self.compiled(9)
        self.run_one(long_sid, 1, 'ok', SLOW_SLEEP_SECONDS)
        for sid in shorts: self.run_one(sid, 1, 'ok', 0.05)
        res = self.results(9, 60)
        self.assertEqual(len(res), 9)
        iv = {f[1]: self.interval(f) for f in res}
        long_end = iv[long_sid][1]
        self.assertTrue(all(iv[s_][1] < long_end for s_ in shorts), 'short jobs waited for the long job')

    def test_third_job_takes_freed_slot_at_once(self):
        a, b, c = self.submit(1), self.submit(2), self.submit(3)
        self.compiled(3)
        self.run_one(a, 1, 'ok', 1.0)
        self.run_one(b, 1, 'ok', 2.0)
        self.run_one(c, 1, 'ok', 0.05)
        res = self.results(3, 30)
        iv = {f[1]: self.interval(f) for f in res}
        self.assertEqual(len(iv), 3)
        self.assertGreaterEqual(iv[c][0], iv[a][1] - 0.05, 'third job started while both slots were held')
        self.assertLess(iv[c][0] - iv[a][1], 1.0, 'freed slot sat idle')

    def test_sigint_with_full_queue_exits_clean(self):
        n = 60
        sids = [self.submit(i + 1) for i in range(n)]
        self.compiled(n)
        for sid in sids: self.run_one(sid, 1, 'ok', 1.0)
        time.sleep(1.0)
        started = time.monotonic()
        rc = self.s.stop(signal.SIGINT, 20)
        self.assertEqual(rc, 0)
        self.assertLess(time.monotonic() - started, 15)
        mine = [l for l in leftovers() if str(self.s.root) in l[3] and int(l[0]) != self.s.p.pid]
        self.assertEqual(mine, [])


if __name__ == '__main__':
    unittest.main(verbosity=2)
