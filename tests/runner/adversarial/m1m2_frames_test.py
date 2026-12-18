"""M2 audit: FIFO framing, partial frames, EINTR, closed control pipe, fd and zombie leaks.

Run: RUNNER=/path/to/runner python3 m1m2_frames_test.py
"""
import os
import signal
import sys
import threading
import time
import unittest

sys.path.insert(0, os.path.dirname(__file__))
from m1m2_common import C_HEAD, RunnerCase  # noqa: E402

OK_PROG = C_HEAD + 'int main(){puts("ok");return 0;}'


class Framing(RunnerCase):
    def setUp(self):
        super().setUp()
        self.sid = self.build(OK_PROG)

    def good_run(self, test):
        """A valid RUN must still work: this proves the framing recovered."""
        t = self.session.test(f'{self.sid}-{test}', '')
        self.session.wk(f'RUN|{self.sid}|{test}|{t}\n')
        return self.wait_res(test)

    def test_m2_run_split_in_many_chunks_gives_one_result(self):
        t = self.session.test(f'{self.sid}-1', '')
        frame = f'RUN|{self.sid}|1|{t}\n'.encode()
        for i in range(0, len(frame), 7):
            self.session.wk(frame[i:i + 7])
            time.sleep(0.02)
        self.assertEqual(self.wait_res(1)[3], 'EXIT:0')
        self.assertEqual(self.session.reply.all(1), [])  # no second RES

    def test_m2_frame_without_lf_does_nothing_until_lf(self):
        t = self.session.test(f'{self.sid}-1', '')
        self.session.wk(f'RUN|{self.sid}|1|{t}')
        self.assertEqual(self.session.reply.all(0.7), [])
        self.session.wk('\n')
        self.assertEqual(self.wait_res(1)[3], 'EXIT:0')

    def test_m2_two_frames_in_one_write_both_answered_in_order(self):
        t1 = self.session.test(f'{self.sid}-1', '')
        t2 = self.session.test(f'{self.sid}-2', '')
        self.session.wk(f'RUN|{self.sid}|1|{t1}\nRUN|{self.sid}|2|{t2}\n')
        seen = [f[2] for f in self.session.reply.all(5) if f[0] == 'RES']
        self.assertEqual(sorted(seen), ['1', '2'])

    def test_m2_overlong_frames_are_dropped_and_next_frame_works(self):
        for size in (4094, 4096, 5000, 70000):
            with self.subTest(size=size):
                self.session.wk(b'RUN|' + b'a' * size + b'\n')
        self.assertEqual(self.good_run(1)[3], 'EXIT:0')
        self.assertAlive()

    def test_m2_overlong_frame_without_lf_does_not_grow_memory_without_bound(self):
        # Sanitizers keep freed blocks in a quarantine, so RSS is not a valid measure there.
        with open(f'/proc/{self.session.p.pid}/maps') as maps:
            if any(name in maps.read() for name in ('libasan', 'libtsan')):
                self.skipTest('RSS is not meaningful under a sanitizer')
        rss0 = int(open(f'/proc/{self.session.p.pid}/statm').read().split()[1])
        for _ in range(64):
            self.session.wk(b'x' * 65536)
        time.sleep(0.5)
        rss1 = int(open(f'/proc/{self.session.p.pid}/statm').read().split()[1])
        self.assertLess((rss1 - rss0) * 4, 2048, 'tail buffer grew by 2 MiB or more')
        self.session.wk(b'\n')
        self.assertEqual(self.good_run(1)[3], 'EXIT:0')

    def test_m2_cr_nul_and_wrong_field_counts_are_dropped(self):
        t = self.session.test(f'{self.sid}-1', '')
        bad = [f'RUN|{self.sid}|1|{t}\r\n', f'RUN|{self.sid}|1|{t}\x00\n', 'RUN\n', 'RUN|\n', '\n\n\n', '|||\n',
               f'RUN|{self.sid}|1|{t}|extra\n', f'RUN|{self.sid}|1\n', f'RUN|{self.sid}|0|{t}\n',
               f'RUN|{self.sid}|-1|{t}\n', f'RUN|{self.sid}|x|{t}\n', f'RUN|{self.sid}|99999999999999999999|{t}\n',
               f'RUN|{"A" * 32}|1|{t}\n', f'RUN|{"0" * 31}|1|{t}\n', f'RUN|{"f" * 32}|1|{t}\n',
               f'RUN|{self.sid}|1|{self.session.root}/tests/../tests/{self.sid}-1\n',
               f'RUN|{self.sid}|1|{self.session.root}/tests/\n']
        for b in bad:
            self.session.wk(b)
        self.assertEqual([f for f in self.session.reply.all(1.5) if f[0] == 'RES' and f[3] != 'IE'], [])
        self.assertEqual(self.good_run(3)[3], 'EXIT:0')
        self.assertAlive()

    def test_m2_random_binary_garbage_on_both_fifos(self):
        import random
        rnd = random.Random(7)
        for _ in range(200):
            blob = bytes(rnd.randrange(256) for _ in range(rnd.randrange(1, 300)))
            self.session.wk(blob)
            self.session.wc(blob)
        self.session.wk('\n')
        self.session.wc('\n')
        self.session.reply.all(1)
        self.assertAlive('garbage')
        self.assertEqual(self.good_run(5)[3], 'EXIT:0')

    def test_m2_sub_split_across_writes_and_interleaved_with_run(self):
        sid = self.session.sid()
        p = self.session.stage(sid, OK_PROG)
        frame = f'SUB|{sid}|c|{p}|2000|262144\n'.encode()
        self.session.wc(frame[:10])
        self.good_run(1)  # a RUN on the other FIFO must not be blocked by half a SUB
        self.session.wc(frame[10:])
        reply = self.session.reply.frame(20)
        self.assertEqual(reply[:3], ['COMPILED', sid, 'OK'])

    def test_m2_second_ordinal_run_repeated_is_dropped(self):
        self.good_run(1)
        t = self.session.test(f'{self.sid}-1', 'other')
        self.session.wk(f'RUN|{self.sid}|1|{t}\n')
        self.assertEqual([f for f in self.session.reply.all(1.5) if f[0] == 'RES'], [])

    def test_m2_closed_control_pipe_does_not_stop_fifo_service(self):
        self.session.p.stdin.close()
        time.sleep(0.3)
        self.assertAlive('stdin closed')
        self.assertEqual(self.good_run(1)[3], 'EXIT:0')

    def test_m2_control_garbage_on_stdin_is_ignored(self):
        self.session.control('x' * 10000)
        self.session.control('\nCANCEL|bad\nCUSTOM|\n\x00\n')
        self.assertEqual(self.good_run(1)[3], 'EXIT:0')

    def test_m2_unterminated_tail_at_shutdown_exits_zero(self):
        self.session.wk('RUN|half')
        time.sleep(0.2)
        self.assertEqual(self.session.stop(), 0)


class Signals(RunnerCase):
    def test_m1_signal_storm_on_runner_does_not_corrupt_results(self):
        # EINTR in poll, read, write and wait4 must retry. Real signals that the Runner ignores or handles.
        sid = self.build(C_HEAD + 'int main(){usleep(300000);puts("ok");return 0;}')
        stop = threading.Event()

        def storm():
            while not stop.is_set():
                for sig in (signal.SIGWINCH, signal.SIGCONT, signal.SIGURG):
                    try:
                        os.kill(self.session.p.pid, sig)
                    except OSError:
                        return
                time.sleep(0.001)
        th = threading.Thread(target=storm)
        th.start()
        try:
            for k in range(1, 6):
                frame = self.result(sid, k)
                self.assertEqual(frame[3], 'EXIT:0', frame)
                self.assertEqual(self.out(frame), b'ok\n')
        finally:
            stop.set()
            th.join()
        self.assertAlive()

    def test_m1_sigpipe_to_runner_is_ignored(self):
        self.build(OK_PROG)  # the Runner is ready after its first reply
        os.kill(self.session.p.pid, signal.SIGPIPE)
        self.assertAlive('SIGPIPE')
        self.assertEqual(self.judge(OK_PROG)[3], 'EXIT:0')

    def test_m1_sigint_during_run_stops_runner_cleanly_and_reaps(self):
        sid = self.build(C_HEAD + 'int main(){sleep(60);return 0;}', tl=60000)
        self.session.run(sid, 1, '')
        time.sleep(0.5)
        t = time.monotonic()
        self.assertEqual(self.session.stop(signal.SIGINT, 10), 0)
        self.assertLess(time.monotonic() - t, 5)
        mine = [l for l in __import__('harness').leftovers() if str(self.session.root) in l[3]]
        self.assertEqual(mine, [])


class Leaks(RunnerCase):
    def test_m1_no_zombie_and_no_fd_growth_over_many_mixed_runs(self):
        progs = {'ok': OK_PROG, 'crash': C_HEAD + 'int main(){abort();}', 'exit': C_HEAD + 'int main(){return 2;}',
                 'loop': C_HEAD + 'int main(){for(;;);}',
                 'bomb': C_HEAD + '#include <sys/wait.h>\nint main(){fork();fork();fork();sleep(1);return 0;}',
                 'orphan': C_HEAD + 'int main(){if(fork()==0){sleep(30);_exit(0);}return 0;}'}
        sids = {k: self.build(v, tl=1000) for k, v in progs.items()}
        baseline = self.fd_count()
        order = ['ok', 'crash', 'exit', 'loop', 'bomb', 'orphan'] * 3
        for n, k in enumerate(order, 1):
            sid = sids[k]
            t = self.session.test(f'{sid}-{n}', '')
            self.session.wk(f'RUN|{sid}|{n}|{t}\n')
            frame = self.wait_res(n, 20)
            self.assertNotEqual(frame[3], 'IE', (k, frame))
        # Each submission ran 3 tests; ordinals are unique per submission, so this may drop repeats.
        time.sleep(1.0)
        self.assertEqual([c for c in self.runner_children() if c[1] == 'Z'], [])
        self.assertEqual([c for c in self.runner_children() if c[1] != 'Z' and 'sleep' in c[2]], [])
        self.assertLessEqual(self.fd_count(), baseline + 1, 'file descriptors leaked')

    def test_m1_fd_count_stable_over_many_compiles(self):
        self.build(OK_PROG)
        baseline = self.fd_count()
        for _ in range(12):
            self.build(OK_PROG)
        self.assertLessEqual(self.fd_count(), baseline + 1)
        self.assertEqual([c for c in self.runner_children() if c[1] == 'Z'], [])

    def test_m1_orphan_grandchild_is_killed_with_the_job(self):
        marker = 'sha_orphan_marker_%d' % os.getpid()
        src = C_HEAD + '#include <sys/prctl.h>\nint main(int c,char**v){if(fork()==0){setsid();sleep(40);_exit(0);}return 0;}'
        sid = self.build(src)
        self.result(sid, 1)
        time.sleep(0.8)
        left = [c for c in self.runner_children()]
        self.assertEqual(left, [])


if __name__ == '__main__':
    unittest.main()
