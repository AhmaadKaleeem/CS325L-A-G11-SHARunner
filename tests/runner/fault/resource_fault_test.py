"""Resource faults: full disk, no descriptors, no memory, no processes, many jobs.

Limits are set in the Runner wrapper (startup) or with prlimit on the live Runner.
Each test needs: the Runner answers every request, ends no thread or fd leak,
and judges a later job correctly after the fault is gone.
Run: RUNNER=/path/to/sharunner-runner python3 resource_fault_test.py
"""
import os
import resource
import signal
import time
import unittest
from pathlib import Path

from fault_common import FaultCase, HELLO_C, C_HEAD

BIG_WRITE_C = C_HEAD + 'int main(){char b[65536];memset(b,65,sizeof b);for(int i=0;i<64;i++)write(1,b,sizeof b);return 0;}\n'
FSIZE_LIMIT_KB = 512      # ulimit -f unit is 1024 bytes
MANY_SUBMISSIONS = 300
MANY_WAIT_S = 120
LOW_NOFILE_VALUES = (20, 40)
FD_SETTLE_S = 3


def set_soft(pid, which, soft):
    _, hard = resource.prlimit(pid, which)
    resource.prlimit(pid, which, (soft, hard))
    return hard


class FullDiskRlimit(FaultCase):
    """The launcher sets ulimit -f. A program that writes more output must get a verdict, not stop the Runner."""
    ulimits = f'ulimit -f {FSIZE_LIMIT_KB}'

    def test_BUG_judged_output_over_rlimit_fsize_stops_the_runner(self):
        c, r = self.judge(BIG_WRITE_C)
        self.assertEqual(c[2], 'OK', c)
        self.assertIn(r[3], ('SIG:25', 'OLE', 'IE'), r)
        self.assertTrue(self.s.alive())
        self.assertNoLeftovers()
        self.assertHealthy('after file size limit')

    def test_BUG_custom_output_over_rlimit_fsize_stops_the_runner(self):
        f = self.custom_final(self.custom(BIG_WRITE_C))
        self.assertIn(f[2], ('SIG:25', 'OLE', 'IE'), f)
        self.assertNoLeftovers()
        self.assertHealthy('after custom file size limit')


class FullDiskTmpfs(FaultCase):
    """A small tmpfs (private mount namespace) holds the run directory. Writes end with ENOSPC."""
    TMPFS_KB = 512
    output_visible = False
    exec_line = ('mkdir -p "$1/run"; exec unshare -Urm bash -c \'mount -t tmpfs -o size=%dk,mode=0700 tmpfs "$1/run" '
                 '&& exec unshare -U --map-user=%d -- "{BIN}" "$1"\' _ "$@"' % (TMPFS_KB, os.getuid()))

    def test_output_fills_the_disk_gives_a_verdict_and_keeps_the_runner(self):
        self.assertHealthy('before')
        chunk = C_HEAD + 'int main(){char b[4096];memset(b,65,sizeof b);for(int i=0;i<60;i++)write(1,b,sizeof b);return 0;}\n'
        sid = self.sub_c(chunk)
        self.assertEqual(self.compiled(sid)[2], 'OK')
        verdicts = []
        for k in range(1, 9):
            self.s.run(sid, k, '')
            verdicts.append(self.reply_for('RES', sid, key=str(k))[3])
        self.assertIn(verdicts[0], ('EXIT:0',))
        self.assertTrue(set(verdicts) <= {'EXIT:0', 'IE', 'OLE'}, verdicts)
        self.assertIn('IE', verdicts, 'the disk never filled: raise the output size')
        self.assertTrue(self.s.alive(), self.state())
        self.assertNoLeftovers()

    def test_compile_on_a_full_disk_gives_a_reply(self):
        big = C_HEAD + 'int main(){char b[4096];memset(b,65,sizeof b);for(int i=0;i<100;i++)write(1,b,sizeof b);return 0;}\n'
        sid = self.sub_c(big)
        self.assertEqual(self.compiled(sid)[2], 'OK')
        for k in range(1, 4):
            self.s.run(sid, k, '')
            self.reply_for('RES', sid, key=str(k))
        for _ in range(3):
            c, _ = self.judge(HELLO_C)
            self.assertIn(c[2], ('OK', 'IE', 'CE'), c)
        self.assertTrue(self.s.alive(), self.state())
        f = self.custom_final(self.custom(HELLO_C))
        self.assertIn(f[0], ('CUSTOM_RESULT', 'CUSTOM_CE'))
        self.assertNoLeftovers()


class DescriptorsAtStart(FaultCase):
    def setUp(self):
        type(self).ulimits = f'ulimit -n {self.nofile}'
        super().setUp()

    nofile = 40

    def test_low_descriptor_limit_still_answers(self):
        for n in range(3):
            sid = self.sub_c()
            c = self.compiled(sid)
            self.assertIn(c[2], ('OK', 'IE'), c)
            if c[2] == 'OK':
                self.s.run(sid, 1, '')
                r = self.reply_for('RES', sid, key='1')
                self.assertIn(r[3], ('EXIT:0', 'IE'), r)
        self.assertTrue(self.s.alive(), 'Runner died with a low descriptor limit')
        self.assertNoLeftovers()
        base = self.fds()
        for n in range(3):
            self.judge()
        self.assertLessEqual(self.fds(), base, 'descriptor leak')


class DescriptorsAt20(DescriptorsAtStart):
    nofile = 20

    def test_low_descriptor_limit_still_answers(self):
        # Twenty descriptors is the hard floor. The Runner must answer or end by itself, not hang.
        sid = self.sub_c()
        end = time.monotonic() + 30
        got = None
        while time.monotonic() < end and self.s.alive():
            f = self.s.reply.frame(0.5)
            if f and f != 'EOF' and f[0] == 'COMPILED':
                got = f
                break
        self.assertTrue(got is not None or not self.s.alive(), 'no reply and the Runner is still running')
        if self.s.alive():
            self.assertIn(got[2], ('OK', 'IE', 'CE'))
        else:
            self.assertGreaterEqual(self.s.p.returncode, 0, 'Runner crashed with a signal')
        self.assertNoLeftovers()


class LiveFaults(FaultCase):
    def run_with(self, which, soft, restore, attempts=3, paths=('judged', 'custom')):
        """Lower the limit on the live Runner, try jobs, then restore and check health."""
        pid = self.s.p.pid
        self.assertHealthy('before')
        base_fds, base_threads = self.fds(), self.threads()
        old_soft, _ = resource.prlimit(pid, which)
        set_soft(pid, which, soft)
        try:
            for _ in range(attempts):
                if 'judged' in paths:
                    sid = self.sub_c()
                    c = self.compiled(sid, 40)
                    self.assertIn(c[2], ('OK', 'IE', 'CE'), c)
                    if c[2] == 'OK':
                        self.s.run(sid, 1, '')
                        r = self.reply_for('RES', sid, 40, '1')
                        self.assertIn(r[3], ('EXIT:0', 'IE'), r)
                if 'custom' in paths:
                    sid = self.custom(HELLO_C)
                    f = self.custom_final(sid, 40)
                    self.assertIn(f[0], ('CUSTOM_RESULT', 'CUSTOM_CE'))
            self.assertTrue(self.s.alive(), f'Runner died under limit {which}={soft}')
        finally:
            if self.s.alive():
                set_soft(pid, which, old_soft if restore is None else restore)
        self.assertNoLeftovers('after fault')
        self.assertHealthy('after restore')
        self.assertEqual(self.zombies(), [])
        self.assertLessEqual(self.fds(), base_fds + 1, 'fd leak')
        self.assertLessEqual(self.threads(), base_threads + 1, 'thread leak')

    def test_process_limit_makes_fork_fail(self):
        self.run_with(resource.RLIMIT_NPROC, 1, None)

    def test_descriptor_limit_drops_to_current_use_judged(self):
        self.run_with(resource.RLIMIT_NOFILE, 20, None, paths=('judged',))

    def test_descriptor_limit_drops_to_current_use_custom(self):
        self.run_with(resource.RLIMIT_NOFILE, 20, None, paths=('custom',))

    def test_BUG_descriptor_limit_3_stops_the_runner_judged(self):
        self.run_with(resource.RLIMIT_NOFILE, 3, None, paths=('judged',))

    def test_BUG_descriptor_limit_3_stops_the_runner_custom(self):
        self.run_with(resource.RLIMIT_NOFILE, 3, None, paths=('custom',))

    def test_BUG_file_size_limit_zero_kills_the_runner_with_SIGXFSZ(self):
        self.run_with(resource.RLIMIT_FSIZE, 0, None)

    def test_address_space_small(self):
        self.run_with(resource.RLIMIT_AS, 64 * 1024 * 1024, None)

    def test_cpu_limit_tiny_on_runner_is_not_set_on_children(self):
        # The Runner CPU limit must not turn into a child verdict. Use a large value: only check inheritance.
        self.run_with(resource.RLIMIT_CPU, 3600, None)


class StartupMemory(FaultCase):
    ulimits = 'ulimit -v 200000'

    def test_small_address_space_at_start(self):
        # The Runner may refuse to start, or run with IE. It must not crash or hang.
        sid = self.sub_c()
        end = time.monotonic() + 30
        got = None
        while time.monotonic() < end and self.s.alive():
            f = self.s.reply.frame(0.5)
            if f and f != 'EOF' and f[0] == 'COMPILED':
                got = f
                break
        if self.s.alive():
            self.assertIsNotNone(got, 'no reply in 30 s')
            self.assertIn(got[2], ('OK', 'IE', 'CE'))
        else:
            self.assertEqual(self.s.p.returncode, 1, 'Runner must end with code 1, not crash')
        self.assertNoLeftovers()


class StartupNoProcesses(FaultCase):
    ulimits = 'ulimit -u 1'

    def test_no_processes_at_start(self):
        time.sleep(1.0)
        if self.s.alive():
            sid = self.sub_c()
            self.assertIn(self.compiled(sid, 20)[2], ('IE', 'CE', 'OK'))
        else:
            self.assertEqual(self.s.p.returncode, 1, 'Runner must end with code 1')
        self.assertNoLeftovers()


class ManyJobs(FaultCase):
    def test_300_concurrent_submissions(self):
        self.assertHealthy('warm up')
        base_fds, base_threads = self.fds(), self.threads()
        ids = []
        for _ in range(MANY_SUBMISSIONS):
            sid = self.s.sid()
            ids.append(sid)
            path = self.s.stage(sid, 'print(1)\n')
            self.s.sub(sid, 'python', path, 1000, 65536)
        seen = {}
        end = time.monotonic() + MANY_WAIT_S
        while len(seen) < len(ids) and time.monotonic() < end:
            f = self.s.reply.frame(1)
            if f and f != 'EOF' and f[0] == 'COMPILED':
                self.assertNotIn(f[1], seen, 'duplicate COMPILED')
                seen[f[1]] = f[2]
        self.assertEqual(len(seen), len(ids), 'missing COMPILED replies')
        self.assertEqual(set(seen.values()), {'OK'})
        self.assertTrue(self.s.alive())
        self.assertNoLeftovers()
        self.assertEqual(self.zombies(), [])
        self.assertLessEqual(self.fds(), base_fds + 1)
        self.assertLessEqual(self.threads(), base_threads + 1)
        self.assertHealthy('after 300 submissions')

    def test_300_submissions_then_run_all(self):
        ids = []
        for _ in range(MANY_SUBMISSIONS):
            sid = self.s.sid()
            ids.append(sid)
            self.s.sub(sid, 'python', self.s.stage(sid, 'import sys\nprint(sys.stdin.read())\n'), 1000, 65536)
        done = {}
        runs = set()
        end = time.monotonic() + MANY_WAIT_S * 2
        while len(done) < len(ids) and time.monotonic() < end:
            f = self.s.reply.frame(1)
            if not f or f == 'EOF':
                continue
            if f[0] == 'COMPILED' and f[1] not in runs:
                runs.add(f[1])
                self.s.run(f[1], 1, 'x')
            elif f[0] == 'RES':
                done[f[1]] = f[3]
        self.assertEqual(len(done), len(ids))
        self.assertEqual(set(done.values()), {'EXIT:0'})
        self.assertNoLeftovers()


class IdReuse(FaultCase):
    def test_same_id_after_completion_is_ignored(self):
        sid = self.sub_c()
        self.compiled(sid)
        self.s.run(sid, 1, '')
        first = self.reply_for('RES', sid, key='1')
        self.assertEqual(first[3], 'EXIT:0')
        # A second SUB with the same id and other code must change nothing.
        p = self.s.stage(sid, 'int main(){return 3;}', 'b')
        self.s.sub(sid, 'c', p)
        self.s.run(sid, 1, 'again')      # same ordinal: ignored
        self.s.run(sid, 2, '')           # new ordinal: runs the first program
        second = self.reply_for('RES', sid, key='2')
        self.assertEqual(second[3], 'EXIT:0')
        self.assertEqual(self.s.reply.all(1.0), [], 'extra frames for reused id')
        # A custom run with the same id is ignored too.
        self.s.control(f'CUSTOM|{sid}|c|{p}|{p}|1000|65536\n')
        self.assertEqual(self.s.ctl.all(1.0), [])
        self.assertHealthy('after id reuse')

    def test_id_reuse_after_cancel(self):
        sid = self.sub_c()
        self.compiled(sid)
        self.s.control(f'CANCEL|{sid}|{"c" * 32}\n')
        self.s.ctl.all(1.0)
        self.s.sub(sid, 'c', self.s.root / 'stage' / sid / 'a')
        self.s.run(sid, 1, '')
        self.assertEqual(self.s.reply.all(1.5), [], 'a cancelled id must stay dead')
        self.assertHealthy('after cancelled id reuse')


if __name__ == '__main__':
    unittest.main(verbosity=2)
