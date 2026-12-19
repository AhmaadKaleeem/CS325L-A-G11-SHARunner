"""Tests for CUSTOM_COMPILED and the OLE result of the GUI custom run.

Run: RUNNER=/path/to/runner python3 custom_events_test.py
"""
import fcntl
import os
import sys
import time
import unittest
from pathlib import Path

sys.path.insert(0, os.path.dirname(__file__))
from custom_extra_test import BROKEN, HELLO, LOOP, Base  # noqa: E402

OUTPUT_LIMIT_BYTES = 8 * 1024 * 1024
OVER_LIMIT_BYTES = 32 * 1024 * 1024
QUIET_S = 3

# Each program writes more than the output limit.
FLOOD = {
    'c': ('#include <stdio.h>\nint main(){char b[65536];for(int i=0;i<65536;i++)b[i]=97;'
          f'for(long n=0;n<{OVER_LIMIT_BYTES}/65536;n++)fwrite(b,1,65536,stdout);return 0;}}'),
    'cpp': ('#include <cstdio>\nint main(){static char b[65536];for(int i=0;i<65536;i++)b[i]=97;'
            f'for(long n=0;n<{OVER_LIMIT_BYTES}/65536;n++)fwrite(b,1,65536,stdout);return 0;}}'),
    'python': ('import sys\nb="a"*65536\n'
               f'for _ in range({OVER_LIMIT_BYTES}//65536): sys.stdout.write(b)\nsys.stdout.flush()'),
}
# A heavy compile time, so that a cancel arrives while the compiler runs.
SLOW_COMPILE = ('constexpr long f(long n){long a=0;for(long i=0;i<n;i++)a+=i%7;return a;}\n'
                'static_assert(f(30000000)>0);\nint main(){}')


class Events(Base):
    def test_compiled_comes_before_result_in_every_language(self):
        for lang in ('c', 'cpp', 'python'):
            with self.subTest(lang=lang):
                sid = self.custom(HELLO[lang], lang)
                frames = [f for f in self.until(sid, {'CUSTOM_RESULT'}) if f[1] == sid]
                kinds = [f[0] for f in frames]
                self.assertEqual(kinds.count('CUSTOM_COMPILED'), 1, frames)
                self.assertEqual(frames[0], ['CUSTOM_COMPILED', sid], frames)
                self.assertEqual(frames[-1][2], 'EXIT:0', frames)

    def test_compiled_comes_before_the_time_limit_frame(self):
        sid = self.custom(LOOP['c'], 'c', tl=500)
        kinds = [f[0] for f in self.until(sid, {'CUSTOM_RESULT'})]
        self.assertLess(kinds.index('CUSTOM_COMPILED'), kinds.index('LIMIT'), kinds)

    def test_compile_error_sends_no_compiled(self):
        for lang in ('c', 'cpp', 'python'):
            with self.subTest(lang=lang):
                sid = self.custom(BROKEN[lang], lang)
                frames = self.until(sid, {'CUSTOM_CE'})
                self.assertEqual([f[0] for f in frames if f[1] == sid], ['CUSTOM_CE'], frames)
                self.assertFalse([f for f in self.session.ctl.all(1) if f[0] == 'CUSTOM_COMPILED'])

    def test_cancel_during_compile_sends_no_compiled_and_no_result(self):
        sid = self.custom(SLOW_COMPILE, 'cpp', tl=5000)
        self.session.control(f'CANCEL|{sid}|{"a" * 32}\n')
        frames = self.until(sid, {'CLEANUP'})
        while frames[-1][3] != 'CLEANED':
            frames += self.until(sid, {'CLEANUP'})
        later = frames + self.session.ctl.all(QUIET_S)
        kinds = [f[0] for f in later]
        self.assertNotIn('CUSTOM_COMPILED', kinds, later)
        self.assertNotIn('CUSTOM_RESULT', kinds, later)
        self.assertAlive()

    def test_cancel_after_compiled_still_cleans_up(self):
        sid = self.custom('#include <unistd.h>\nint main(){sleep(60);}', 'c', tl=5000)
        self.until(sid, {'CUSTOM_COMPILED'})
        self.session.control(f'CANCEL|{sid}|{"b" * 32}\n')
        frames = self.until(sid, {'CLEANUP'})
        while frames[-1][3] != 'CLEANED':
            frames += self.until(sid, {'CLEANUP'})
        self.assertNotIn('CUSTOM_RESULT', [f[0] for f in frames + self.session.ctl.all(1)])
        self.assertEqual(self.programs(), [])


class OutputLimit(Base):
    def test_flood_gives_ole_and_keeps_partial_output_in_every_language(self):
        for lang in ('c', 'cpp', 'python'):
            with self.subTest(lang=lang):
                f = self.final(self.custom(FLOOD[lang], lang, tl=20000))
                self.assertEqual([f[0], f[2]], ["CUSTOM_RESULT", "OLE"], f)
                size = Path(f[5]).stat().st_size
                self.assertGreater(size, 0)
                self.assertLessEqual(size, OUTPUT_LIMIT_BYTES)
                self.assertEqual(self.programs(), [])
        self.assertAlive()

    def test_output_at_the_limit_is_not_ole(self):
        src = ('#include <stdio.h>\nint main(){char b[65536];for(int i=0;i<65536;i++)b[i]=97;'
               f'for(long n=0;n<{OUTPUT_LIMIT_BYTES}/65536;n++)fwrite(b,1,65536,stdout);return 0;}}')
        f = self.final(self.custom(src, 'c', tl=10000))
        self.assertEqual(f[2], 'EXIT:0', f)
        self.assertEqual(Path(f[5]).stat().st_size, OUTPUT_LIMIT_BYTES)


class SlowReader(Base):
    """The GUI may read stdout late. A final answer must wait for it and must not be dropped."""

    F_SETPIPE_SZ = 1031

    def test_result_survives_a_gui_that_reads_late(self):
        # One pipe slot. The CUSTOM_COMPILED frame fills it, so the result cannot be written yet.
        fcntl.fcntl(self.session.p.stdout.fileno(), self.F_SETPIPE_SZ, 4096)
        sid = self.custom(HELLO['c'], 'c')
        time.sleep(2.5)
        frames = [f for f in self.until(sid, {'CUSTOM_RESULT'}) if f[1] == sid]
        self.assertEqual(frames[-1][0], 'CUSTOM_RESULT', frames)
        self.assertEqual(frames[-1][2], 'EXIT:0', frames)


if __name__ == '__main__':
    unittest.main()
