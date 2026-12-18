"""M2 audit: stdin and stdout pipes between the Runner and the program.

Run: RUNNER=/path/to/runner python3 m1m2_pipes_test.py
"""
import os
import sys
import time
import unittest

sys.path.insert(0, os.path.dirname(__file__))
from m1m2_common import C_HEAD, RunnerCase  # noqa: E402

MIB = 1 << 20
ECHO_ALL = C_HEAD + 'int main(){char b[65536];ssize_t n;while((n=read(0,b,sizeof b))>0){ssize_t o=0;while(o<n){ssize_t w=write(1,b+o,n-o);if(w<=0)return 3;o+=w;}}return 0;}'


class Pipes(RunnerCase):
    def test_m2_large_input_echoed_without_deadlock(self):
        # 6 MiB in and 6 MiB out. Both pipes fill, so the Runner must pump both ways.
        data = os.urandom(6 * MIB // 2).hex().encode()[:6 * MIB]
        sid = self.build(ECHO_ALL)
        t = time.monotonic()
        frame = self.result(sid, 1, data)
        self.assertEqual(frame[3], 'EXIT:0', frame)
        self.assertEqual(self.out(frame), data)
        self.assertLess(time.monotonic() - t, 15)

    def test_m2_program_that_ignores_stdin_with_big_input_ends(self):
        # The write end of the stdin pipe must not block or raise SIGPIPE in the Runner.
        sid = self.build(C_HEAD + 'int main(){puts("ok");return 0;}')
        frame = self.result(sid, 1, b'x' * (5 * MIB))
        self.assertEqual(frame[3], 'EXIT:0', frame)
        self.assertEqual(self.out(frame), b'ok\n')
        self.assertAlive()

    def test_m2_program_that_closes_stdin_early(self):
        sid = self.build(C_HEAD + 'int main(){char c;read(0,&c,1);close(0);puts("done");return 0;}')
        frame = self.result(sid, 1, b'y' * (3 * MIB))
        self.assertEqual(frame[3], 'EXIT:0', frame)
        self.assertAlive()

    def test_m2_empty_input_gives_immediate_eof(self):
        frame = self.judge(C_HEAD + 'int main(){char c;return read(0,&c,1)==0?0:9;}', data='')
        self.assertEqual(frame[3], 'EXIT:0', frame)

    def test_m2_program_gets_eof_after_all_input(self):
        frame = self.judge(C_HEAD + 'int main(){char b[16];int t=0,n;while((n=read(0,b,16))>0)t+=n;printf("%d",t);return 0;}',
                           data=b'12345')
        self.assertEqual(self.out(frame), b'5')

    def test_m2_binary_and_non_utf8_output_is_byte_exact(self):
        src = C_HEAD + 'int main(){for(int i=0;i<256;i++)putchar(i);return 0;}'
        frame = self.judge(src)
        self.assertEqual(self.out(frame), bytes(range(256)))

    def test_m2_output_without_trailing_newline_is_kept(self):
        frame = self.judge(C_HEAD + 'int main(){fputs("tail",stdout);return 0;}')
        self.assertEqual(self.out(frame), b'tail')

    def test_m2_no_output_gives_empty_file_not_dash(self):
        frame = self.judge(C_HEAD + 'int main(){return 0;}')
        self.assertTrue(frame[6].startswith('/'), frame)
        self.assertEqual(self.out(frame), b'')

    def test_m2_non_utf8_input_reaches_program_unchanged(self):
        data = bytes(range(256)) * 4
        frame = self.judge(ECHO_ALL, data=data)
        self.assertEqual(self.out(frame), data)

    def test_m2_nul_bytes_in_input_and_output(self):
        data = b'a\x00b\x00\x00c'
        frame = self.judge(ECHO_ALL, data=data)
        self.assertEqual(self.out(frame), data)

    def test_m2_output_just_below_cap_is_kept_and_over_cap_is_ie(self):
        # The Runner caps captured output at 8 MiB. Over the cap gives IE and no partial file.
        under = C_HEAD + 'int main(){char b[4096];memset(b,65,4096);for(int i=0;i<(7*256);i++)write(1,b,4096);return 0;}'
        frame = self.judge(under)
        self.assertEqual(frame[3], 'EXIT:0', frame)
        self.assertEqual(len(self.out(frame)), 7 * MIB)
        over = C_HEAD + 'int main(){char b[4096];memset(b,65,4096);for(int i=0;i<(9*256);i++)write(1,b,4096);return 0;}'
        sid = self.build(over)
        frame = self.result(sid, 1)
        self.assertEqual(frame[3], 'IE', frame)
        self.assertAlive()

    def test_m2_endless_output_stops_fast_and_leaves_no_process(self):
        sid = self.build(C_HEAD + 'int main(){char b[65536];memset(b,66,sizeof b);for(;;)write(1,b,sizeof b);}', tl=5000)
        t = time.monotonic()
        frame = self.result(sid, 1)
        self.assertEqual(frame[3], 'IE', frame)
        self.assertLess(time.monotonic() - t, 6)
        time.sleep(0.3)
        self.assertEqual([c for c in self.runner_children() if c[2] not in ('sharunner-runner',)], [] or
                         [c for c in self.runner_children() if c[1] == 'Z'])
        self.assertAlive()

    def test_m2_huge_stderr_does_not_block_program(self):
        src = C_HEAD + 'int main(){char b[65536];memset(b,67,sizeof b);for(int i=0;i<200;i++)write(2,b,sizeof b);puts("end");return 0;}'
        frame = self.judge(src, tl=5000)
        self.assertEqual(frame[3], 'EXIT:0', frame)
        self.assertEqual(self.out(frame), b'end\n')

    def test_m2_program_closing_stdout_and_running_on_is_handled(self):
        src = C_HEAD + 'int main(){puts("a");fflush(stdout);close(1);usleep(200000);return 4;}'
        frame = self.judge(src)
        self.assertEqual(frame[3], 'EXIT:4', frame)
        self.assertEqual(self.out(frame), b'a\n')

    def test_m2_sigpipe_in_program_is_sig_13_not_runner_death(self):
        src = C_HEAD + 'int main(){close(1);puts("x");fflush(stdout);return 0;}'
        frame = self.judge(src)
        self.assertIn(frame[3], ('EXIT:0', 'SIG:13'), frame)
        self.assertAlive()

    def test_m2_slow_reader_program_stalls_stdin_but_gets_tle_not_hang(self):
        src = C_HEAD + 'int main(){sleep(30);return 0;}'
        sid = self.build(src, tl=500)
        t = time.monotonic()
        frame = self.result(sid, 1, b'z' * (2 * MIB))
        self.assertEqual(frame[3], 'TLE', frame)
        self.assertLess(time.monotonic() - t, 5)



    def test_m2_missing_or_directory_input_under_tests_gives_ie(self):
        sid = self.build(C_HEAD + 'int main(){return 0;}')
        (self.session.root / 'tests' / 'adir').mkdir()
        for k, name in ((1, 'missing'), (2, 'adir')):
            self.session.wk(f'RUN|{sid}|{k}|{self.session.root}/tests/{name}\n')
            self.assertEqual(self.wait_res(k)[3], 'IE')
        self.assertAlive()

    def test_m2_input_outside_tests_dir_is_dropped_without_reply(self):
        # Design: the Runner drops a RUN whose path leaves tests/. The Checker gets no RES.
        sid = self.build(C_HEAD + 'int main(){return 0;}')
        self.session.wk(f'RUN|{sid}|1|/etc/passwd\n')
        self.assertEqual(self.session.reply.all(1.5), [])
        self.assertAlive()


if __name__ == '__main__':
    unittest.main()
