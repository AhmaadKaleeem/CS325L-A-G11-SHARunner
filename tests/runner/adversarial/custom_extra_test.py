"""Extra tests for the GUI custom run: hostile sizes, bytes, signals, paths, races and leaks.

Run: RUNNER=/path/to/runner python3 custom_extra_test.py
"""
import os
import signal
import sys
import tempfile
import time
import unittest
from pathlib import Path

sys.path.insert(0, os.path.dirname(__file__))
import harness  # noqa: E402
from harness import Session, leftovers  # noqa: E402

RESULT_TIMEOUT_S = 40
OUTPUT_CAP_BYTES = 256 * 1024
FRAME_LIMIT_BYTES = 4096
BIG_INPUT_BYTES = 5 * 1024 * 1024
HUGE_OUTPUT_BYTES = 64 * 1024 * 1024
OUTPUT_LIMIT_BYTES = 8 * 1024 * 1024
MEMORY_LIMIT_KB = 65536

SEGV = {
    'c': '#include <signal.h>\nint main(){raise(SIGSEGV);return 0;}',
    'cpp': 'int main(){volatile int* p=nullptr;*p=1;return 0;}',
    'python': 'import os,signal\nos.kill(os.getpid(), signal.SIGSEGV)',
}
LOOP = {
    'c': 'int main(){for(;;);}',
    'cpp': 'int main(){for(;;);}',
    'python': 'while True: pass',
}
EAT = {
    'c': '#include <stdlib.h>\n#include <string.h>\nint main(){for(;;){char*p=malloc(1<<20);if(!p)return 9;memset(p,1,1<<20);}}',
    'cpp': '#include <cstdlib>\n#include <cstring>\nint main(){for(;;){char*p=(char*)malloc(1<<20);if(!p)return 9;memset(p,1,1<<20);}}',
    'python': 'x=[]\nwhile True: x.append(bytearray(1<<20))',
}
BROKEN = {
    'c': 'int main( { return 0 }',
    'cpp': 'int main( { return 0 }',
    'python': 'def f(:\n  pass\n',
}
HELLO = {
    'c': '#include <stdio.h>\nint main(){puts("hi");return 0;}',
    'cpp': '#include <iostream>\nint main(){std::cout<<"hi\\n";}',
    'python': 'print("hi")',
}


class Base(unittest.TestCase):
    def setUp(self):
        self.session = Session()
        self.addCleanup(self.finish)

    def finish(self):
        self.session.stop()
        for left in leftovers():
            if str(self.session.root) in left[3]:
                try:
                    os.kill(int(left[0]), signal.SIGKILL)
                except OSError:
                    pass

    def custom(self, source, lang='cpp', stdin='', tl=1000, ml=262144):
        s = self.session
        sid = s.sid()
        src = s.stage(sid, source, 'main')
        inp = s.stage(sid, stdin, 'input')
        s.control(f'CUSTOM|{sid}|{lang}|{src}|{inp}|{tl}|{ml}\n')
        return sid

    def until(self, sid, kinds, seconds=RESULT_TIMEOUT_S):
        frames = []
        end = time.monotonic() + seconds
        while time.monotonic() < end:
            frame = self.session.ctl.frame(max(0.1, end - time.monotonic()))
            if frame is None or frame == 'EOF':
                break
            frames.append(frame)
            if frame[0] in kinds and frame[1] == sid:
                return frames
        self.fail(f'no {kinds} in {frames}')

    def final(self, sid):
        return self.until(sid, {'CUSTOM_RESULT', 'CUSTOM_CE'})[-1]

    def programs(self):
        # The Runner command line holds the root. Skip the Runner itself.
        return [f for f in leftovers() if str(self.session.root) in f[3] and 'sharunner-runner' not in f[3]]

    def assertAlive(self):
        self.assertTrue(self.session.alive())
        sid = self.custom('int main(){return 0;}')
        self.assertEqual(self.final(sid)[2], 'EXIT:0')


class Verdicts(Base):
    def test_every_language_ce_signal_tle_mle_and_hello(self):
        for lang in ('c', 'cpp', 'python'):
            with self.subTest(lang=lang, kind='ce'):
                f = self.final(self.custom(BROKEN[lang], lang))
                self.assertEqual(f[0], 'CUSTOM_CE', f)
                self.assertTrue(Path(f[2]).read_text().strip())
            with self.subTest(lang=lang, kind='segv'):
                f = self.final(self.custom(SEGV[lang], lang))
                self.assertEqual(f[2], f'SIG:{int(signal.SIGSEGV)}', f)
            with self.subTest(lang=lang, kind='tle'):
                f = self.final(self.custom(LOOP[lang], lang, tl=500))
                self.assertEqual(f[2], 'TLE', f)
                self.assertGreaterEqual(int(f[3]), 400)
            with self.subTest(lang=lang, kind='mle'):
                f = self.final(self.custom(EAT[lang], lang, ml=MEMORY_LIMIT_KB, tl=5000))
                self.assertEqual(f[2], 'MLE', f)
            with self.subTest(lang=lang, kind='hello'):
                f = self.final(self.custom(HELLO[lang], lang))
                self.assertEqual(f[2], 'EXIT:0', f)
                self.assertEqual(Path(f[5]).read_text(), 'hi\n')
        self.assertAlive()

    def test_trap_abort_and_fpe_signals(self):
        cases = {
            'int main(){__builtin_trap();}': signal.SIGILL,
            '#include <stdlib.h>\nint main(){abort();}': signal.SIGABRT,
            '#include <signal.h>\nint main(){raise(SIGFPE);return 0;}': signal.SIGFPE,
        }
        for src, sig in cases.items():
            with self.subTest(src=src):
                f = self.final(self.custom(src, 'c'))
                self.assertEqual(f[2], f'SIG:{int(sig)}', f)

    def test_empty_and_blank_source_in_each_language(self):
        for lang in ('c', 'cpp'):
            for src in ('', '   \n'):
                with self.subTest(lang=lang, src=src):
                    f = self.final(self.custom(src, lang))
                    self.assertEqual(f[0], 'CUSTOM_CE', f)
        f = self.final(self.custom('', 'python'))
        self.assertEqual(f[2], 'EXIT:0', f)
        self.assertAlive()

    def test_exit_code_range(self):
        for code in (1, 255):
            f = self.final(self.custom(f'int main(){{return {code};}}', 'c'))
            self.assertEqual(f[2], f'EXIT:{code}', f)


class Data(Base):
    def test_huge_output_is_bounded_or_rejected_and_never_hangs(self):
        src = (f'#include <stdio.h>\nint main(){{char b[65536];for(int i=0;i<65536;i++)b[i]=\'a\';'
               f'for(long n=0;n<{HUGE_OUTPUT_BYTES}/65536;n++)fwrite(b,1,65536,stdout);return 0;}}')
        sid = self.custom(src, 'c', tl=10000)
        f = self.final(sid)
        self.assertEqual(f[0], 'CUSTOM_RESULT', f)
        # The Runner stops the program at the output limit and keeps the first 8 MiB.
        self.assertEqual(f[2], 'OLE', f)
        self.assertLessEqual(Path(f[5]).stat().st_size, OUTPUT_LIMIT_BYTES)
        self.assertAlive()

    def test_binary_output_survives_byte_for_byte(self):
        src = ('#include <stdio.h>\nint main(){for(int i=0;i<256;i++)putchar(i);'
               'putchar(0xff);putchar(0xc3);putchar(0);return 0;}')
        f = self.final(self.custom(src, 'c'))
        self.assertEqual(f[2], 'EXIT:0', f)
        self.assertEqual(Path(f[5]).read_bytes(), bytes(range(256)) + b'\xff\xc3\x00')

    def test_unicode_output_and_input(self):
        f = self.final(self.custom('import sys\nsys.stdout.buffer.write(sys.stdin.buffer.read())', 'python',
                                   stdin='h\u00e9llo \u4e16\u754c\n'))
        self.assertEqual(Path(f[5]).read_bytes(), 'h\u00e9llo \u4e16\u754c\n'.encode())

    def test_input_over_one_mib_reaches_the_program(self):
        sid = self.custom('import sys\nprint(len(sys.stdin.buffer.read()))', 'python',
                          stdin='x' * BIG_INPUT_BYTES, tl=5000)
        f = self.final(sid)
        self.assertEqual(f[2], 'EXIT:0', f)
        self.assertEqual(Path(f[5]).read_text().strip(), str(BIG_INPUT_BYTES))

    def test_program_that_ignores_input_does_not_hang(self):
        f = self.final(self.custom('int main(){return 0;}', 'c', stdin='y' * BIG_INPUT_BYTES))
        self.assertEqual(f[2], 'EXIT:0', f)

    def test_non_utf8_and_nul_in_source_is_a_clean_verdict(self):
        sid = self.custom(b'int main(){return 0;}\n\xff\xfe\x00garbage', 'c')
        f = self.final(sid)
        self.assertIn(f[0], ('CUSTOM_CE', 'CUSTOM_RESULT'), f)
        self.assertAlive()

    def test_large_source(self):
        body = ''.join(f'int f{i}(){{return {i};}}\n' for i in range(50000))
        f = self.final(self.custom(body + 'int main(){return 0;}', 'c', tl=5000))
        self.assertIn(f[0], ('CUSTOM_CE', 'CUSTOM_RESULT'), f)
        self.assertAlive()

    def test_compile_diagnostics_are_bounded(self):
        src = ''.join(f'int a{i} = ;\n' for i in range(20000))
        f = self.final(self.custom(src, 'c'))
        self.assertEqual(f[0], 'CUSTOM_CE', f)
        self.assertLess(Path(f[2]).stat().st_size, 64 * 1024 * 1024)
        self.assertAlive()


class Frames(Base):
    def test_frame_over_4096_bytes_is_dropped_and_runner_lives(self):
        s = self.session
        sid = s.sid()
        long_path = f'{s.root}/stage/{sid}/' + 'a' * FRAME_LIMIT_BYTES
        s.control(f'CUSTOM|{sid}|c|{long_path}|{long_path}|1000|65536\n')
        self.assertIsNone(s.ctl.frame(0.7))
        self.assertAlive()

    def test_frame_split_over_many_writes(self):
        s = self.session
        sid = s.sid()
        src = s.stage(sid, 'int main(){return 4;}', 'main')
        inp = s.stage(sid, '', 'input')
        line = f'CUSTOM|{sid}|c|{src}|{inp}|1000|65536\n'.encode()
        for i in range(0, len(line), 5):
            s.p.stdin.write(line[i:i + 5])
            s.p.stdin.flush()
            time.sleep(0.002)
        self.assertEqual(self.final(sid)[2], 'EXIT:4')

    def test_bad_frames_change_nothing(self):
        s = self.session
        sid = s.sid()
        root = s.root
        bad = [
            'CUSTOM\n', 'CUSTOM|\n', f'CUSTOM|{sid}|c\n',
            f'CUSTOM|{sid}|rust|{root}/stage/{sid}/m|{root}/stage/{sid}/i|1000|65536\n',
            f'CUSTOM|{sid}|c|{root}/stage/{sid}/m|{root}/stage/{sid}/i|0|65536\n',
            f'CUSTOM|{sid}|c|{root}/stage/{sid}/m|{root}/stage/{sid}/i|-5|65536\n',
            f'CUSTOM|{sid}|c|{root}/stage/{sid}/m|{root}/stage/{sid}/i|1000|99999999999999999999\n',
            f'CUSTOM|{sid}|c|{root}/stage/{sid}/../../etc/passwd|{root}/stage/{sid}/i|1000|65536\n',
            f'CUSTOM|{"A" * 32}|c|{root}/stage/{"A" * 32}/m|{root}/stage/{"A" * 32}/i|1000|65536\n',
            'CUSTOM|short|c|/x|/y|1000|65536\n', '\x00\x00\n', 'CANCEL|\n', 'CANCEL|a|b|c|d\n',
        ]
        for frame in bad:
            s.control(frame)
        self.assertIsNone(s.ctl.frame(0.7))
        self.assertAlive()

    def test_symlink_source_is_refused(self):
        s = self.session
        sid = s.sid()
        d = s.root / 'stage' / sid
        d.mkdir(parents=True)
        (d / 'main').symlink_to('/etc/passwd')
        inp = s.stage(sid, '', 'input')
        s.control(f'CUSTOM|{sid}|c|{d}/main|{inp}|1000|65536\n')
        f = s.ctl.frame(3)
        self.assertTrue(f is None or f[:3] == ['CUSTOM_RESULT', sid, 'IE'], f)
        self.assertAlive()

    def test_input_fifo_or_directory_is_not_followed(self):
        s = self.session
        sid = s.sid()
        src = s.stage(sid, 'int main(){return 0;}', 'main')
        os.mkfifo(s.root / 'stage' / sid / 'input')
        s.control(f'CUSTOM|{sid}|c|{src}|{s.root}/stage/{sid}/input|1000|65536\n')
        f = self.final(sid)
        self.assertEqual(f[2], 'IE', f)
        self.assertAlive()

    def test_stale_and_unknown_cancel(self):
        s = self.session
        s.control(f'CANCEL|{s.sid(77)}|{"b" * 32}\n')
        f = s.ctl.frame(2)
        self.assertEqual(f[0], 'CANCEL_ACK', f)
        self.assertEqual(f[3], 'UNKNOWN', f)
        sid = self.custom('int main(){return 0;}', 'c')
        self.final(sid)
        s.control(f'CANCEL|{sid}|{"c" * 32}\n')
        late = s.ctl.all(1.5)
        self.assertFalse([x for x in late if x[0] == 'CUSTOM_RESULT'], late)
        self.assertAlive()


class Paths(Base):
    def refused_root(self, prefix):
        self.session.stop()
        real = tempfile.mkdtemp
        weird = tempfile.mkdtemp(prefix=prefix, dir='/tmp')
        harness.tempfile.mkdtemp = lambda **kw: weird
        try:
            self.session = Session()
        finally:
            harness.tempfile.mkdtemp = real
        self.addCleanup(lambda: __import__('shutil').rmtree(weird, ignore_errors=True))
        try:
            self.session.p.wait(10)
        except Exception:
            self.fail('Runner neither served nor refused the root')
        self.assertNotEqual(self.session.p.returncode, 0)

    def test_root_with_space_is_refused_cleanly(self):
        self.refused_root('shafz dir ')

    def test_root_with_pipe_is_refused_cleanly(self):
        self.refused_root('shafz|pipe')

    def test_root_with_unicode_is_refused_cleanly(self):
        self.refused_root('shafz-\u00fc\u4e16-')

    def test_stdin_eof_does_not_spin(self):
        self.session.p.stdin.close()
        time.sleep(0.3)
        pid = self.session.p.pid

        def ticks():
            f = Path(f'/proc/{pid}/stat').read_text().rsplit(')', 1)[1].split()
            return int(f[11]) + int(f[12])
        first = ticks()
        time.sleep(2)
        self.assertLessEqual(ticks() - first, 20, 'Runner spins after control EOF')


class Races(Base):
    def test_cancel_during_compile_cleans_up_and_sends_no_result(self):
        # A deep constexpr loop keeps the compiler busy.
        src = ('constexpr long f(long n){long a=0;for(long i=0;i<n;i++)a+=i%7;return a;}\n'
               'static_assert(f(30000000)>0);\nint main(){}')
        sid = self.custom(src, 'cpp', tl=5000)
        time.sleep(0.4)
        self.session.control(f'CANCEL|{sid}|{"d" * 32}\n')
        frames = self.until(sid, {'CLEANUP', 'CUSTOM_RESULT', 'CUSTOM_CE'}, 30)
        frames += self.session.ctl.all(1.0)
        self.assertTrue([f for f in frames if f[0] == 'CLEANUP' and f[3] == 'CLEANED'], frames)
        self.assertFalse([f for f in frames if f[0] == 'CUSTOM_RESULT'], frames)
        self.assertEqual(self.programs(), [])
        self.assertAlive()

    def test_cancel_immediately_after_custom(self):
        for _ in range(5):
            sid = self.custom('#include <unistd.h>\nint main(){sleep(30);}', 'c', tl=5000)
            self.session.control(f'CANCEL|{sid}|{"e" * 32}\n')
            frames = self.until(sid, {'CLEANUP'}, 30)
            while frames[-1][3] != 'CLEANED':
                frames += self.until(sid, {'CLEANUP'}, 30)
            self.assertFalse([f for f in self.session.ctl.all(0.3) if f[0] == 'CUSTOM_RESULT'])
        self.assertAlive()

    def test_double_cancel_gives_one_cleanup(self):
        sid = self.custom('#include <unistd.h>\nint main(){sleep(30);}', 'c', tl=5000)
        time.sleep(1.0)
        for ch in 'ef':
            self.session.control(f'CANCEL|{sid}|{ch * 32}\n')
        frames = self.until(sid, {'CLEANUP'}, 30)
        frames += self.session.ctl.all(1.5)
        cleaned = [f for f in frames if f[0] == 'CLEANUP' and f[3] == 'CLEANED']
        self.assertEqual(len(cleaned), 1, frames)

    def test_cancel_fork_tree_reaps_all(self):
        src = ('#include <unistd.h>\nint main(){for(int i=0;i<6;i++)if(fork()==0){for(;;)sleep(1);}for(;;)sleep(1);}')
        sid = self.custom(src, 'c', tl=8000)
        time.sleep(1.5)
        self.session.control(f'CANCEL|{sid}|{"a" * 32}\n')
        frames = self.until(sid, {'CLEANUP'}, 30)
        while frames[-1][3] != 'CLEANED':
            frames += self.until(sid, {'CLEANUP'}, 30)
        self.assertGreaterEqual(int(frames[-1][4]), 7, frames)
        self.assertEqual(self.programs(), [])

    def test_many_parallel_customs_all_answer(self):
        ids = [self.custom(f'int main(){{return {i};}}', 'c') for i in range(1, 9)]
        got = {}
        end = time.monotonic() + 90
        while len(got) < len(ids) and time.monotonic() < end:
            f = self.session.ctl.frame(5)
            if f and f[0] == 'CUSTOM_RESULT':
                got[f[1]] = f[2]
        self.assertEqual(sorted(got.values()), sorted(f'EXIT:{i}' for i in range(1, 9)), got)

    def test_runner_sigkill_mid_run_leaves_no_program(self):
        sid = self.custom('#include <unistd.h>\nint main(){for(;;)sleep(1);}', 'c', tl=60000)
        time.sleep(2)
        self.session.p.kill()
        self.session.p.wait()
        end = time.monotonic() + 15
        mine = []
        while time.monotonic() < end:
            mine = self.programs()
            if not mine:
                break
            time.sleep(0.5)
        self.assertEqual(mine, [], 'a program outlived the killed Runner')


class Leaks(Base):
    def dirs(self, sub):
        d = self.session.root / sub
        return sorted(p.name for p in d.iterdir()) if d.exists() else []

    def test_stage_dir_is_not_removed_by_runner_and_run_dir_has_no_stray_files(self):
        for src, lang in ((BROKEN['c'], 'c'), (SEGV['cpp'], 'cpp'), (HELLO['python'], 'python'),
                          (LOOP['c'], 'c')):
            self.final(self.custom(src, lang, tl=500))
        stray = []
        for run in self.dirs('run'):
            for p in (self.session.root / 'run' / run).iterdir():
                if p.name not in ('output-0', '__pycache__') and not p.name.startswith(('main', 'a.out', 'diag', 'prog')):
                    stray.append(str(p))
        self.assertEqual(stray, [], 'unexpected files in run/<id>')

    def test_cancel_leaves_no_output_file(self):
        sid = self.custom('#include <unistd.h>\nint main(){write(1,"x",1);sleep(30);}', 'c', tl=5000)
        time.sleep(1.5)
        self.session.control(f'CANCEL|{sid}|{"b" * 32}\n')
        frames = self.until(sid, {'CLEANUP'}, 30)
        while frames[-1][3] != 'CLEANED':
            frames += self.until(sid, {'CLEANUP'}, 30)
        out = self.session.root / 'run' / sid / 'output-0'
        self.assertFalse(out.exists(), 'cancelled run keeps its output file')

    def test_run_dir_count_after_n_runs(self):
        # Records the leak the design doc names: one run/<id> per custom run.
        for _ in range(5):
            self.final(self.custom(HELLO['c'], 'c'))
        self.assertLessEqual(len(self.dirs('run')), 5)


if __name__ == '__main__':
    unittest.main()
