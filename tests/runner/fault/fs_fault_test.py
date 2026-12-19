"""Filesystem and FIFO faults: bad session root, deleted or swapped files, odd inputs, closed peers.

Every case needs a reply for each request (or silence for a hostile frame), a live Runner,
no leftover process and a correct verdict for a later job.
Run: RUNNER=/path/to/sharunner-runner python3 fs_fault_test.py
"""
import os
import shutil
import time
import unittest
from pathlib import Path

from fault_common import FaultCase, HELLO_C, C_HEAD

SLEEPER_C = C_HEAD + 'int main(){usleep(2500000);puts("hi");return 0;}\n'
COUNT_C = C_HEAD + 'int main(){char b[65536];long n=0;ssize_t k;while((k=read(0,b,sizeof b))>0)n+=k;printf("%ld\\n",n);return 0;}\n'
BIG_SOURCE_BYTES = 1024 * 1024
HUGE_SOURCE_BYTES = 10 * 1024 * 1024
BIG_INPUT_BYTES = 20 * 1024 * 1024
LONG_PATH_BYTES = 4000
FRAME_TOO_LONG_BYTES = 4100
QUIET_S = 1.5


class SessionRoot(FaultCase):
    def test_root_mode_widened_gives_ie_then_recovers(self):
        self.assertHealthy('before')
        os.chmod(self.s.root, 0o755)
        c, r = self.judge()
        self.assertEqual(c[2], 'IE', c)
        os.chmod(self.s.root, 0o700)
        self.assertHealthy('after chmod back')

    def test_run_directory_read_only_gives_ie_then_recovers(self):
        self.assertHealthy('before')
        run = self.s.root / 'run'
        os.chmod(run, 0o500)
        try:
            c, _ = self.judge()
            self.assertEqual(c[2], 'IE', c)
            f = self.custom_final(self.custom(HELLO_C))
            self.assertEqual(f[2], 'IE', f)
        finally:
            os.chmod(run, 0o700)
        self.assertHealthy('after chmod back')

    def test_workspace_read_only_gives_ie_for_run_only(self):
        sid = self.sub_c()
        self.assertEqual(self.compiled(sid)[2], 'OK')
        work = self.s.root / 'run' / sid
        os.chmod(work, 0o500)
        try:
            self.s.run(sid, 1, '')
            self.assertEqual(self.reply_for('RES', sid, key='1')[3], 'IE')
        finally:
            os.chmod(work, 0o700)
        self.s.run(sid, 2, '')
        self.assertEqual(self.reply_for('RES', sid, key='2')[3], 'EXIT:0')

    def test_workspace_deleted_between_compile_and_run(self):
        sid = self.sub_c()
        self.assertEqual(self.compiled(sid)[2], 'OK')
        shutil.rmtree(self.s.root / 'run' / sid)
        self.s.run(sid, 1, '')
        self.assertEqual(self.reply_for('RES', sid, key='1')[3], 'IE')
        self.assertHealthy('after workspace delete')

    def test_session_root_deleted_during_run(self):
        sid = self.sub_c(SLEEPER_C)
        self.assertEqual(self.compiled(sid)[2], 'OK')
        self.s.run(sid, 1, '')
        time.sleep(0.5)
        shutil.rmtree(self.s.root)
        got = None
        end = time.monotonic() + 15
        while time.monotonic() < end and self.s.alive():
            f = self.s.reply.frame(0.5)
            if f and f != 'EOF' and f[0] == 'RES':
                got = f
                break
        self.assertTrue(self.s.alive(), 'Runner stopped after root deleted')
        self.assertIsNotNone(got, 'no RES after root deleted')
        self.assertIn(got[3], ('IE', 'EXIT:0'))
        # A new request must get IE, not silence.
        sid2 = self.s.sid()
        p = self.s.stage(sid2, HELLO_C)
        self.s.sub(sid2, 'c', p)
        self.assertEqual(self.compiled(sid2, 20)[2], 'IE')
        self.assertNoLeftovers()
        self.assertEqual(self.s.stop(), self.s.p.returncode)
        self.assertIsNotNone(self.s.p.returncode)

    def test_fifo_files_unlinked_while_running(self):
        self.assertHealthy('before')
        for f in self.s.fifo:
            f.unlink()
        self.assertHealthy('after FIFO files were unlinked')


class StageFiles(FaultCase):
    def fill_slots(self):
        """Occupy both slots with 2.5 s programs. Return their ids."""
        ids = []
        for _ in range(2):
            sid = self.sub_c(SLEEPER_C)
            self.assertEqual(self.compiled(sid)[2], 'OK')
            ids.append(sid)
        for sid in ids:
            self.s.run(sid, 1, '')
        time.sleep(0.4)
        return ids

    def test_stage_dir_deleted_before_sub(self):
        sid = self.s.sid()
        path = self.s.stage(sid, HELLO_C)
        shutil.rmtree(path.parent)
        self.s.sub(sid, 'c', path)
        self.assertEqual(self.compiled(sid)[2], 'IE')
        self.assertHealthy()

    def test_stage_dir_deleted_while_job_waits_in_queue(self):
        busy = self.fill_slots()
        sid = self.sub_c()
        time.sleep(0.2)
        shutil.rmtree(self.s.root / 'stage' / sid)
        # The Runner opened the source at SUB time, so the compile must still work.
        self.assertEqual(self.compiled(sid, 30)[2], 'OK')
        for b in busy:
            self.reply_for('RES', b, key='1')
        self.assertHealthy()

    def test_source_replaced_by_symlink_while_job_waits(self):
        busy = self.fill_slots()
        sid = self.sub_c()
        time.sleep(0.2)
        src = self.s.root / 'stage' / sid / 'a'
        src.unlink()
        src.symlink_to('/etc/passwd')
        self.assertEqual(self.compiled(sid, 30)[2], 'OK')
        self.s.run(sid, 1, '')
        r = self.reply_for('RES', sid, key='1')
        self.assertEqual(Path(r[6]).read_text(), 'hi\n')
        for b in busy:
            self.reply_for('RES', b, key='1')
        self.assertHealthy()

    def test_source_is_symlink_at_sub_time_gets_no_reply(self):
        sid = self.s.sid()
        d = self.s.root / 'stage' / sid
        d.mkdir(parents=True)
        (d / 'a').symlink_to('/etc/passwd')
        self.s.sub(sid, 'c', d / 'a')
        self.assertEqual(self.s.reply.all(QUIET_S), [])
        self.assertHealthy()

    def test_stage_dir_is_symlink_gets_no_reply(self):
        real = self.s.root / 'elsewhere'
        real.mkdir()
        (real / 'a').write_text(HELLO_C)
        sid = self.s.sid()
        (self.s.root / 'stage').mkdir(exist_ok=True)
        (self.s.root / 'stage' / sid).symlink_to(real)
        self.s.sub(sid, 'c', self.s.root / 'stage' / sid / 'a')
        self.assertEqual(self.s.reply.all(QUIET_S), [])
        self.assertHealthy()

    def test_source_of_other_id_is_refused(self):
        a, b = self.s.sid(), self.s.sid()
        pb = self.s.stage(b, HELLO_C)
        self.s.sub(a, 'c', pb)
        self.assertEqual(self.s.reply.all(QUIET_S), [])
        self.assertHealthy()

    def test_source_is_directory_gives_ie(self):
        sid = self.s.sid()
        d = self.s.root / 'stage' / sid / 'a'
        d.mkdir(parents=True)
        self.s.sub(sid, 'c', d)
        self.assertEqual(self.compiled(sid)[2], 'IE')
        self.assertHealthy()

    def test_source_is_fifo_gives_ie_without_blocking(self):
        sid = self.s.sid()
        d = self.s.root / 'stage' / sid
        d.mkdir(parents=True)
        os.mkfifo(d / 'a')
        self.s.sub(sid, 'c', d / 'a')
        self.assertEqual(self.compiled(sid, 10)[2], 'IE')
        self.assertHealthy()

    def test_missing_source_gives_ie(self):
        sid = self.s.sid()
        self.s.sub(sid, 'c', self.s.root / 'stage' / sid / 'nothing')
        self.assertEqual(self.compiled(sid)[2], 'IE')
        self.assertHealthy()


class InputFiles(FaultCase):
    def run_input(self, make):
        sid = self.sub_c(COUNT_C)
        self.assertEqual(self.compiled(sid)[2], 'OK')
        path = make(self.s.root / 'tests' / f'{sid}-1')
        self.s.wk(f'RUN|{sid}|1|{path}\n')
        return self.reply_for('RES', sid, key='1')

    def test_input_is_directory(self):
        r = self.run_input(lambda p: (p.mkdir(), p)[1])
        self.assertEqual(r[3], 'IE')
        self.assertHealthy()

    def test_input_is_fifo(self):
        r = self.run_input(lambda p: (os.mkfifo(p), p)[1])
        self.assertEqual(r[3], 'IE')
        self.assertHealthy()

    def test_input_is_symlink_to_dev_zero(self):
        r = self.run_input(lambda p: (p.symlink_to('/dev/zero'), p)[1])
        self.assertEqual(r[3], 'IE')
        self.assertHealthy()

    def test_input_is_missing(self):
        r = self.run_input(lambda p: p)
        self.assertEqual(r[3], 'IE')
        self.assertHealthy()

    def test_input_outside_tests_directory(self):
        sid = self.sub_c(COUNT_C)
        self.compiled(sid)
        self.s.wk(f'RUN|{sid}|1|/etc/passwd\n')
        self.assertEqual(self.reply_for('RES', sid, key='1')[3], 'IE')
        self.assertHealthy()

    def test_input_with_nul_and_non_utf8_bytes(self):
        data = bytes(range(256)) * 40 + b'\0\0\xff\xfe'
        sid = self.sub_c(COUNT_C)
        self.compiled(sid)
        self.s.run(sid, 1, data)
        r = self.reply_for('RES', sid, key='1')
        self.assertEqual(r[3], 'EXIT:0')
        self.assertEqual(Path(r[6]).read_text().strip(), str(len(data)))

    def test_input_20_mib(self):
        sid = self.sub_c(COUNT_C)
        self.compiled(sid)
        self.s.run(sid, 1, b'x' * BIG_INPUT_BYTES)
        r = self.reply_for('RES', sid, key='1')
        self.assertEqual(r[3], 'EXIT:0')
        self.assertEqual(Path(r[6]).read_text().strip(), str(BIG_INPUT_BYTES))

    def test_custom_input_is_directory_or_fifo(self):
        for kind in ('dir', 'fifo'):
            sid = self.s.sid()
            src = self.s.stage(sid, HELLO_C, 'main')
            inp = self.s.root / 'stage' / sid / 'input'
            inp.mkdir() if kind == 'dir' else os.mkfifo(inp)
            self.s.control(f'CUSTOM|{sid}|c|{src}|{inp}|1000|65536\n')
            self.assertEqual(self.custom_final(sid)[2], 'IE', kind)
        self.assertHealthy()

    def test_custom_input_is_missing(self):
        sid = self.s.sid()
        src = self.s.stage(sid, HELLO_C, 'main')
        self.s.control(f'CUSTOM|{sid}|c|{src}|{self.s.root}/stage/{sid}/input|1000|65536\n')
        self.assertEqual(self.custom_final(sid)[2], 'IE')
        self.assertHealthy()


class SourceShapes(FaultCase):
    def result_of(self, src, lang='c'):
        c, r = self.judge(src, lang)
        return c, r

    def test_empty_source_every_language(self):
        for lang in ('c', 'cpp'):
            c, _ = self.result_of(b'', lang)
            self.assertEqual(c[2], 'CE', (lang, c))
        c, r = self.result_of(b'', 'python')
        self.assertIn(c[2], ('OK', 'CE'))
        if r:
            self.assertEqual(r[3], 'EXIT:0')
        self.assertHealthy()

    def test_one_mib_source(self):
        src = '/*' + 'a' * BIG_SOURCE_BYTES + '*/\n' + HELLO_C
        c, r = self.judge(src)
        self.assertEqual((c[2], r[3]), ('OK', 'EXIT:0'))
        self.assertHealthy()

    def test_ten_mib_source(self):
        src = '/*' + 'a' * HUGE_SOURCE_BYTES + '*/\n' + HELLO_C
        c, r = self.judge(src, seconds=60)
        self.assertEqual((c[2], r[3]), ('OK', 'EXIT:0'))
        self.assertHealthy()

    def test_nul_byte_in_source(self):
        c, r = self.judge(b'/* \0\0 */\n' + HELLO_C.encode())
        self.assertEqual(c[2], 'OK', c)
        c, r = self.judge(b'print(1)\n# \0\n', 'python')
        self.assertIn(c[2], ('OK', 'CE'))
        self.assertHealthy()

    def test_non_utf8_bytes_in_source(self):
        for lang, src in (('c', b'/* \xff\xfe\x80 */\n' + HELLO_C.encode()),
                          ('cpp', b'// \xff\xfe\x80\nint main(){return 0;}\n'),
                          ('python', b'# \xff\xfe\n' b'print(1)\n')):
            c, r = self.judge(src, lang)
            self.assertIn(c[2], ('OK', 'CE'), (lang, c))
            if lang != 'python':
                self.assertEqual(c[2], 'OK', (lang, c))
        self.assertHealthy()

    def test_unicode_identifiers(self):
        cases = (('c', 'int main(){int caf\u00e9=3;printf("%d\\n",caf\u00e9);return 0;}\n', '#include <stdio.h>\n'),
                 ('cpp', 'int main(){int caf\u00e9=3;return caf\u00e9-3;}\n', ''),
                 ('python', 'caf\u00e9 = 3\nprint(caf\u00e9)\n', ''))
        for lang, body, head in cases:
            c, r = self.judge((head + body).encode(), lang)
            self.assertEqual(c[2], 'OK', (lang, c))
            self.assertEqual(r[3], 'EXIT:0', (lang, r))

    def test_path_of_4000_bytes(self):
        sid = self.s.sid()
        base = str(self.s.root / 'stage' / sid)
        parts = []
        while len(base) + 1 + sum(len(x) + 1 for x in parts) < LONG_PATH_BYTES - 110:
            parts.append('d' * 100)
        d = Path(base).joinpath(*parts)
        try:
            d.mkdir(parents=True)
        except OSError:
            self.skipTest('the file system refuses this path')
        src = d / 'a'
        src.write_text(HELLO_C)
        self.s.sub(sid, 'c', src)
        reply = self.compiled(sid)
        self.assertIn(reply[2], ('OK', 'IE'), reply)
        self.assertHealthy()

    def test_frame_longer_than_4096_is_dropped(self):
        sid = self.s.sid()
        self.s.sub(sid, 'c', '/' + 'a' * FRAME_TOO_LONG_BYTES)
        self.assertEqual(self.s.reply.all(QUIET_S), [])
        self.assertHealthy()


class Peers(FaultCase):
    def reopen(self):
        s = self.s
        for fd in s.fds:
            os.close(fd)
        s.fds = [os.open(f, os.O_RDWR | os.O_NONBLOCK) for f in s.fifo]
        s.contest, s.checker, s.replies = s.fds
        s.reply.fd, s.reply.pending = s.replies, b''

    def test_checker_closes_and_reopens_during_run(self):
        sid = self.sub_c(C_HEAD + 'int main(){usleep(1500000);puts("hi");return 0;}\n')
        self.compiled(sid)
        self.s.run(sid, 1, '')
        time.sleep(0.4)
        self.reopen()
        r = self.reply_for('RES', sid, key='1')
        self.assertEqual(r[3], 'EXIT:0')
        self.assertHealthy()

    def test_contest_side_closes_and_reopens(self):
        self.reopen()
        self.assertHealthy('after peers reopened')
        self.reopen()
        sid = self.sub_c()
        self.assertEqual(self.compiled(sid)[2], 'OK')

    def test_partial_frame_then_peer_reopen_then_garbage_line(self):
        self.s.wc('SUB|abc')
        self.reopen()
        self.s.wc('\n')
        self.assertHealthy('after a partial frame')

    def test_reply_fifo_never_read_ends_the_runner_cleanly(self):
        # Replies cannot leave. The Runner must end by itself with code 1. It must not hang.
        s = self.s
        base = s.root / 'stage'
        self.assertHealthy('before')
        end = time.monotonic() + 25
        n = 1000
        while time.monotonic() < end and s.alive():
            chunk = b''.join(b'SUB|%032x|c|%s/%032x/a|1000|1000\n' % (i, str(base).encode(), i) for i in range(n, n + 63))
            n += 63
            try:
                os.write(s.contest, chunk)
            except BlockingIOError:
                time.sleep(0.05)
        self.assertFalse(s.alive(), 'the Runner kept running with a full reply FIFO')
        self.assertEqual(s.p.returncode, 1)
        self.assertNoLeftovers()

    def test_slow_reader_gets_every_reply(self):
        s = self.s
        base = s.root / 'stage'
        count = 500
        self.s.n = 10000
        for i in range(1, count + 1):
            s.wc(f'SUB|{i:032x}|c|{base}/{i:032x}/a|1000|1000\n')
        time.sleep(0.5)
        got = set()
        while len(got) < count:
            f = s.reply.frame(3)
            if not f or f == 'EOF':
                break
            got.add(f[1])
        self.assertEqual(len(got), count)
        self.assertHealthy()


if __name__ == '__main__':
    unittest.main(verbosity=2)
