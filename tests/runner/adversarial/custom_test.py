"""Tests for the GUI custom run: CUSTOM, CANCEL, CUSTOM_RESULT, CUSTOM_CE, LIMIT and CLEANUP on stdout.

Run: RUNNER=/path/to/runner python3 custom_test.py
"""
import os
import signal
import sys
import time
import unittest
from pathlib import Path

sys.path.insert(0, os.path.dirname(__file__))
from harness import Session, leftovers  # noqa: E402


class Custom(unittest.TestCase):
    def setUp(self):
        self.session = Session()
        self.addCleanup(self.finish)

    def finish(self):
        self.session.stop()
        for left in leftovers():
            if str(self.session.root) in left[3]:
                os.kill(int(left[0]), signal.SIGKILL)

    def custom(self, source, lang='cpp', stdin='', tl=1000, ml=262144):
        s = self.session
        sid = s.sid()
        src = s.stage(sid, source, 'main')
        inp = s.stage(sid, stdin, 'input')
        s.control(f'CUSTOM|{sid}|{lang}|{src}|{inp}|{tl}|{ml}\n')
        return sid

    def until(self, sid, kinds, seconds=20):
        """Read stdout frames for this id until one of the kinds arrives. Return all frames."""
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

    def test_cpp_reads_input_and_writes_output(self):
        sid = self.custom('#include <iostream>\nint main(){int a,b;std::cin>>a>>b;std::cout<<a+b<<"\\n";}', stdin='3 4\n')
        result = self.until(sid, {'CUSTOM_RESULT', 'CUSTOM_CE'})[-1]
        self.assertEqual(result[:3], ['CUSTOM_RESULT', sid, 'EXIT:0'], result)
        self.assertEqual(Path(result[5]).read_text(), '7\n')
        self.assertGreater(int(result[4]), 0)

    def test_python_runs(self):
        sid = self.custom('print(input()[::-1])', 'python', 'abc\n')
        result = self.until(sid, {'CUSTOM_RESULT', 'CUSTOM_CE'})[-1]
        self.assertEqual(result[2], 'EXIT:0', result)
        self.assertEqual(Path(result[5]).read_text(), 'cba\n')

    def test_compile_error_gives_diagnostics(self):
        sid = self.custom('int main( { return 0 }')
        frame = self.until(sid, {'CUSTOM_RESULT', 'CUSTOM_CE'})[-1]
        self.assertEqual(frame[:2], ['CUSTOM_CE', sid], frame)
        self.assertIn('error', Path(frame[2]).read_text())

    def test_time_limit_sends_limit_before_result(self):
        sid = self.custom('int main(){for(;;);}', tl=500)
        frames = self.until(sid, {'CUSTOM_RESULT'})
        self.assertIn(['LIMIT', sid, '0', 'TLE'], frames)
        self.assertEqual(frames[-1][2], 'TLE', frames)

    def test_runtime_error_exit(self):
        sid = self.custom('int main(){return 3;}')
        self.assertEqual(self.until(sid, {'CUSTOM_RESULT'})[-1][2], 'EXIT:3')

    def test_cancel_running_program_cleans_up_and_sends_no_result(self):
        sid = self.custom('#include <unistd.h>\nint main(){sleep(60);}', tl=5000)
        time.sleep(1.5)
        self.session.control(f'CANCEL|{sid}|{"a" * 32}\n')
        frames = self.until(sid, {'CLEANUP'})
        while frames[-1][3] != 'CLEANED':
            frames += self.until(sid, {'CLEANUP'})
        self.assertEqual(frames[-1][2], '0')
        self.assertFalse([f for f in self.session.ctl.all(1) if f[0] == 'CUSTOM_RESULT'])

    def test_wrong_stage_path_is_dropped_and_runner_lives(self):
        s = self.session
        sid = s.sid()
        s.control(f'CUSTOM|{sid}|c|/etc/passwd|/etc/passwd|1000|65536\n')
        self.assertEqual(s.ctl.frame(0.5), None)
        sid = self.custom('int main(){return 0;}')
        self.assertEqual(self.until(sid, {'CUSTOM_RESULT'})[-1][2], 'EXIT:0')

    def test_repeated_id_changes_nothing(self):
        sid = self.custom('int main(){return 0;}')
        self.until(sid, {'CUSTOM_RESULT'})
        s = self.session
        s.control(f'CUSTOM|{sid}|cpp|{s.root}/stage/{sid}/main|{s.root}/stage/{sid}/input|1000|65536\n')
        self.assertEqual(s.ctl.frame(1), None)


if __name__ == '__main__':
    unittest.main()
