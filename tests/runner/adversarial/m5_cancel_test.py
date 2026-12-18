"""M5 cancel tests: queued and running jobs, storms, repeated cancel and slot reuse.

CANCEL goes to the Runner on stdin as CANCEL|<id>|<request id>.
A cancelled job must give no RES. The slots must stay usable and the overlap must stay at two or less.
Run: RUNNER=/path/to/runner python3 m5_cancel_test.py
"""
import os
import random
import signal
import sys
import time
import unittest

sys.path.insert(0, os.path.dirname(__file__))
from harness import leftovers  # noqa: E402
from m5_slots_test import Base, MAX_ACTIVE_JOBS, max_overlap  # noqa: E402

REQUEST_ID = 'c' * 32
STORM_SUBMISSION_COUNT = 60
STORM_SEED = 5
HOLD_SECONDS = 1.5


class Cancel(Base):
    def cancel(self, sid):
        self.s.control(f'CANCEL|{sid}|{REQUEST_ID}\n')

    def test_cancel_queued_job_never_runs(self):
        a, b, c = self.submit(1), self.submit(2), self.submit(3)
        self.compiled(3)
        self.run_one(a, 1, 'ok', HOLD_SECONDS)
        self.run_one(b, 1, 'ok', HOLD_SECONDS)
        self.run_one(c, 1, 'ok', 0.05)
        time.sleep(0.5)
        self.cancel(c)
        frames = self.s.ctl.all(1.0)
        self.assertIn(['CLEANUP', c, '0', 'CLEANED', '0', '0'], frames)
        res = self.results(2, 20)
        self.assertEqual({f[1] for f in res}, {a, b})
        self.assertEqual(self.results(1, 2), [], 'cancelled queued job produced a RES')

    def test_cancel_running_job_frees_slot_for_queue(self):
        a, b, c = self.submit(1), self.submit(2), self.submit(3)
        self.compiled(3)
        self.run_one(a, 1, 'ok', 20.0)
        self.run_one(b, 1, 'ok', HOLD_SECONDS)
        self.run_one(c, 1, 'ok', 0.05)
        time.sleep(0.5)
        t = time.monotonic()
        self.cancel(a)
        res = self.results(2, 20)
        self.assertEqual({f[1] for f in res}, {b, c})
        self.assertLess(time.monotonic() - t, 8, 'cancel kept the slot too long')
        self.assertTrue(self.s.alive())

    def test_cancel_same_id_running_and_queued_and_repeated(self):
        a, b = self.submit(1), self.submit(2)
        self.compiled(2)
        for k in (1, 2, 3): self.run_one(a, k, 'ok', 20.0)
        self.run_one(b, 1, 'ok', 0.05)
        time.sleep(0.5)
        for _ in range(5): self.cancel(a)
        res = self.results(1, 20)
        self.assertEqual([f[1] for f in res], [b])
        self.assertEqual(self.results(1, 2), [], 'RES after cancel')
        # Both slots free again.
        t = [self.submit(10 + i) for i in range(2)]
        self.compiled(2)
        for sid in t: self.run_one(sid, 1, 'ok', 0.4)
        again = self.results(2, 20)
        self.assertEqual(max_overlap([self.interval(f) for f in again]), 2)
        self.assertEqual(self.leftover(), [])

    def test_cancel_unknown_and_finished_ids(self):
        sid = self.submit(1)
        self.compiled(1)
        self.run_one(sid, 1, 'ok', 0.05)
        self.assertEqual(len(self.results(1)), 1)
        self.cancel(sid)
        self.cancel(self.s.sid(777))
        self.cancel(self.s.sid(777))
        frames = self.s.ctl.all(1.0)
        acks = [f for f in frames if f[0] == 'CANCEL_ACK']
        self.assertIn(['CANCEL_ACK', self.s.sid(777), REQUEST_ID, 'UNKNOWN'], acks)
        self.assertTrue(self.s.alive())

    def test_cancel_during_compile_queue(self):
        """Cancel a SUB that is still queued for compile."""
        hold = [self.submit(i + 1) for i in range(2)]
        self.compiled(2)
        for sid in hold: self.run_one(sid, 1, 'ok', HOLD_SECONDS)
        time.sleep(0.5)  # Both jobs hold the slots. The next SUB must wait in the queue.
        late = self.submit(50)
        time.sleep(0.2)
        self.cancel(late)
        frames = self.s.reply.all(6)
        got = {f[1] for f in frames if f[0] == 'COMPILED'}
        self.assertNotIn(late, got, 'COMPILED sent for a cancelled submission')
        self.assertEqual(len([f for f in frames if f[0] == 'RES']), 2)

    def leftover(self):
        return [l for l in leftovers() if str(self.s.root) in l[3] and int(l[0]) != self.s.p.pid]

    def test_cancel_storm(self):
        """Random cancels over queued and running jobs. Survivors finish. No RES for victims."""
        rng = random.Random(STORM_SEED)
        n = STORM_SUBMISSION_COUNT
        sids = [self.submit(i + 1) for i in range(n)]
        self.assertEqual(len(self.compiled(n, 120)), n)
        for sid in sids: self.run_one(sid, 1, 'ok', 0.3)
        victims = set(rng.sample(sids, n // 2))
        order = list(victims)
        rng.shuffle(order)
        for sid in order:
            self.cancel(sid)
            time.sleep(rng.random() * 0.05)
        survivors = set(sids) - victims
        res = self.results(n, 120)
        got = {f[1] for f in res}
        # A victim may finish before the cancel arrives. A survivor must always finish.
        self.assertTrue(survivors <= got, f'{len(survivors - got)} survivors lost')
        # CANCEL removes the output of a victim that had already finished, so skip those files.
        self.assertLessEqual(max_overlap([self.interval(f) for f in res if f[1] in survivors or os.path.exists(f[6])]),
                             MAX_ACTIVE_JOBS)
        self.assertTrue(self.s.alive())
        # Slots still work.
        t = [self.submit(500 + i) for i in range(4)]
        self.compiled(4)
        for sid in t: self.run_one(sid, 1, 'ok', 0.3)
        again = self.results(4, 30)
        self.assertEqual(len(again), 4)
        self.assertEqual(max_overlap([self.interval(f) for f in again]), 2)
        self.assertEqual(self.leftover(), [])

    def test_cancel_every_running_job_repeatedly(self):
        """Cancel each job right after it starts. The Runner must neither hang nor leak."""
        n = 24
        sids = [self.submit(i + 1) for i in range(n)]
        self.compiled(n, 60)
        for sid in sids: self.run_one(sid, 1, 'ok', 30.0)
        t = time.monotonic()
        for sid in sids:
            time.sleep(0.15)
            self.cancel(sid)
        self.s.ctl.all(3.0)
        self.assertEqual(self.results(1, 2), [])
        self.assertLess(time.monotonic() - t, 60)
        time.sleep(1.0)
        self.assertEqual(self.leftover(), [])
        a = self.submit(900)
        self.compiled(1)
        self.run_one(a, 1, 'ok', 0.05)
        self.assertEqual(len(self.results(1, 20)), 1)


if __name__ == '__main__':
    unittest.main(verbosity=2)
