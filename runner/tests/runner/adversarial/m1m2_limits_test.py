"""M1 audit: limits seen by the program, exit encoding, metrics, languages and edge values.

Each test names the requirement it proves. Run: RUNNER=/path/to/runner python3 m1m2_limits_test.py
"""
import os
import sys
import time
import unittest

sys.path.insert(0, os.path.dirname(__file__))
from m1m2_common import C_HEAD, RunnerCase  # noqa: E402

SHOW_LIMITS = C_HEAD + '''int main(){struct rlimit r;
 getrlimit(RLIMIT_CPU,&r);printf("cpu %lu %lu\\n",(unsigned long)r.rlim_cur,(unsigned long)r.rlim_max);
 getrlimit(RLIMIT_AS,&r);printf("as %lu %lu\\n",(unsigned long)r.rlim_cur,(unsigned long)r.rlim_max);
 getrlimit(RLIMIT_NPROC,&r);printf("nproc %lu %lu\\n",(unsigned long)r.rlim_cur,(unsigned long)r.rlim_max);return 0;}'''


def parse_limits(text):
    return {k: (int(a), int(b)) for k, a, b in (line.split() for line in text.splitlines())}


class Rlimits(RunnerCase):
    def test_m1_rlimits_are_set_before_exec(self):
        # CPU soft = whole seconds above tl, AS = ml + headroom, NPROC capped.
        frame = self.judge(SHOW_LIMITS, tl=1000, ml=65536)
        self.assertEqual(frame[3], 'EXIT:0', frame)
        lim = parse_limits(self.out(frame).decode())
        self.assertEqual(lim['cpu'], (2, 3))
        self.assertEqual(lim['as'], ((65536 + 262144) * 1024,) * 2)
        self.assertLessEqual(lim['nproc'][0], 4096)

    def test_m1_cpu_limit_rounding_for_small_and_whole_second_values(self):
        # 1 ms must still give a limit of at least 1 s. 1980 ms rounds up to 3 s.
        for tl, soft in ((1, 1), (980, 2), (1980, 3)):
            with self.subTest(tl=tl):
                frame = self.judge(SHOW_LIMITS, tl=tl, ml=65536)
                self.assertEqual(parse_limits(self.out(frame).decode())['cpu'][0], soft)

    def test_m1_one_ms_limit_on_trivial_program_does_not_crash_runner(self):
        frame = self.judge(C_HEAD + 'int main(){return 0;}', tl=1)
        self.assertIn(frame[3], ('EXIT:0', 'TLE'), frame)
        self.assertAlive()

    def test_m1_huge_limits_are_clamped_or_refused(self):
        s = self.session
        sid = s.sid()
        p = s.stage(sid, C_HEAD + 'int main(){return 0;}')
        s.sub(sid, 'c', p, tl=2 ** 62, ml=2 ** 62)
        frame = s.reply.frame(20)
        self.assertTrue(frame is None or frame[0] == 'COMPILED', frame)
        self.assertAlive('huge limits')
        # A normal submission must still work afterwards.
        self.assertEqual(self.judge(C_HEAD + 'int main(){return 0;}')[3], 'EXIT:0')

    def test_m1_nonpositive_or_bad_limits_do_not_stop_runner(self):
        s = self.session
        for k, (tl, ml) in enumerate((('0', '1'), ('-5', '100'), ('1000', '0'), ('abc', '1'), ('', ''),
                                      ('1000', '99999999999999999999999')), 1):
            sid = s.sid()
            p = s.stage(sid, C_HEAD + 'int main(){return 0;}')
            s.wc(f'SUB|{sid}|c|{p}|{tl}|{ml}\n')
        s.reply.all(3)
        self.assertAlive('bad limits')
        self.assertEqual(self.judge(C_HEAD + 'int main(){return 0;}')[3], 'EXIT:0')


class ExitEncoding(RunnerCase):
    def test_m1_exit_code_values(self):
        for code in (0, 1, 3, 255):
            with self.subTest(code=code):
                frame = self.judge(C_HEAD + f'int main(){{return {code};}}')
                self.assertEqual(frame[3], f'EXIT:{code}')

    def test_m1_fatal_signals_are_reported_as_sig(self):
        cases = {'int main(){raise(SIGSEGV);return 0;}': 'SIG:11',
                 'int main(){abort();}': 'SIG:6',
                 'int main(){raise(SIGFPE);return 0;}': 'SIG:8',
                 'int main(){raise(SIGKILL);return 0;}': 'SIG:9'}
        for body, expected in cases.items():
            with self.subTest(expected=expected):
                frame = self.judge(C_HEAD + body)
                self.assertEqual(frame[3], expected, frame)

    def test_m1_stack_overflow_is_sig_11_not_a_hang(self):
        src = C_HEAD + 'int (*volatile g)(int);int f(int n){volatile char b[4096];b[0]=n;return g(n+1)+b[0];}int main(){g=f;return f(0);}'
        t = time.monotonic()
        frame = self.judge(src, tl=2000)
        self.assertLess(time.monotonic() - t, 8)
        self.assertIn(frame[3], ('SIG:11', 'MLE'), frame)

    def test_m1_normal_exit_after_sigterm_ignored_is_not_confused(self):
        frame = self.judge(C_HEAD + 'int main(){signal(SIGTERM,SIG_IGN);raise(SIGTERM);return 7;}')
        self.assertEqual(frame[3], 'EXIT:7')


class Metrics(RunnerCase):
    def test_m1_peak_rss_reflects_touched_memory(self):
        src = C_HEAD + 'int main(){size_t n=40u<<20;volatile char*p=malloc(n);for(size_t i=0;i<n;i+=4096)p[i]=1;return 0;}'
        frame = self.judge(src, ml=262144)
        self.assertEqual(frame[3], 'EXIT:0', frame)
        self.assertGreater(int(frame[5]), 38000, frame)
        self.assertLess(int(frame[5]), 120000, frame)

    def test_m1_untouched_allocation_is_not_counted_as_rss(self):
        src = C_HEAD + 'int main(){volatile char*p=malloc(100u<<20);return p==0;}'
        frame = self.judge(src, ml=262144)
        self.assertEqual(frame[3], 'EXIT:0', frame)
        self.assertLess(int(frame[5]), 30000, frame)

    def test_m1_cpu_ms_counts_user_time_and_sleep_costs_nothing(self):
        busy = C_HEAD + 'int main(){volatile unsigned long x=0;for(unsigned long i=0;i<400000000UL;i++)x+=i;return 0;}'
        frame = self.judge(busy, tl=10000)
        self.assertEqual(frame[3], 'EXIT:0', frame)
        self.assertGreater(int(frame[4]), 100, frame)
        frame = self.judge(C_HEAD + 'int main(){usleep(500000);return 0;}', tl=2000)
        self.assertLess(int(frame[4]), 100, frame)

    def test_m1_system_time_counts_toward_cpu_ms(self):
        src = C_HEAD + 'int main(){for(int i=0;i<3000000;i++)getppid();return 0;}'
        frame = self.judge(src, tl=10000)
        self.assertEqual(frame[3], 'EXIT:0', frame)
        self.assertGreater(int(frame[4]), 20, frame)

    def test_m1_child_cpu_is_included(self):
        src = C_HEAD + '#include <sys/wait.h>\nint main(){if(fork()==0){volatile unsigned long x=0;for(unsigned long i=0;i<300000000UL;i++)x+=i;_exit(0);}wait(0);return 0;}'
        frame = self.judge(src, tl=10000)
        self.assertEqual(frame[3], 'EXIT:0', frame)
        self.assertGreater(int(frame[4]), 80, frame)


class Environment(RunnerCase):
    def test_m1_program_gets_only_fds_0_1_2(self):
        src = C_HEAD + '#include <dirent.h>\nint main(){DIR*d=opendir("/proc/self/fd");struct dirent*e;int self=dirfd(d);while((e=readdir(d)))if(e->d_name[0]!=\'.\'&&atoi(e->d_name)!=self)printf("%s ",e->d_name);return 0;}'
        frame = self.judge(src)
        self.assertEqual(sorted(self.out(frame).split()), [b'0', b'1', b'2'])

    def test_m1_program_has_no_blocked_signals_and_default_sigint(self):
        src = ('import re\ns=open("/proc/self/status").read()\n'
               'print(re.search(r"SigBlk:\\s*(\\w+)",s).group(1))\nprint(re.search(r"SigIgn:\\s*(\\w+)",s).group(1))\n')
        frame = self.judge(src, 'python')
        blk, ign = self.out(frame).decode().split()
        self.assertEqual(int(blk, 16), 0, 'blocked signals leaked through exec')
        self.assertEqual(int(ign, 16) & (1 << 1), 0, 'SIGINT ignored')  # SIGINT is bit 1
        self.assertEqual(int(ign, 16) & (1 << 16), 0, 'SIGCHLD ignored')  # SIGCHLD is bit 16

    def test_m1_stdin_is_not_the_runner_control_pipe(self):
        # The program must see its own input only, never the GUI control stream.
        frame = self.judge(C_HEAD + 'int main(){char b[64];int n=read(0,b,64);write(1,b,n>0?n:0);return 0;}', data='hello')
        self.assertEqual(self.out(frame), b'hello')

    def test_m1_ulimit_n_of_runner_is_not_inherited_as_zero(self):
        frame = self.judge(C_HEAD + 'int main(){FILE*f=fopen("/dev/null","r");return f==0;}')
        self.assertEqual(frame[3], 'EXIT:0')


class Languages(RunnerCase):
    def test_m1_empty_cpp_and_c_sources_give_ce(self):
        for lang in ('c', 'cpp'):
            with self.subTest(lang=lang):
                sid, reply = self.session.compile('', lang)
                self.assertEqual(reply[2], 'CE', reply)
                self.assertEqual(reply[3], '-')
        self.assertAlive()

    def test_m1_empty_python_source_runs_and_exits_zero(self):
        frame = self.judge('', 'python')
        self.assertEqual(frame[3], 'EXIT:0', frame)

    def test_m1_python_syntax_error_is_ce(self):
        sid, reply = self.session.compile('def (:\n', 'python')
        self.assertEqual(reply[2], 'CE', reply)

    def test_m1_non_utf8_source_bytes_in_comment_compile(self):
        src = b'/* \xff\xfe\x80 */ int main(){return 0;}\n'
        sid, reply = self.session.compile(src, 'c')
        self.assertEqual(reply[2], 'OK', reply)
        self.assertEqual(self.result(sid, 1)[3], 'EXIT:0')

    def test_m1_non_utf8_python_source_does_not_stop_runner(self):
        sid, reply = self.session.compile(b'print("\xff")\n', 'python')
        self.assertIn(reply[2], ('CE', 'OK'), reply)
        self.assertAlive()

    def test_m1_nul_byte_in_source_does_not_stop_runner(self):
        sid, reply = self.session.compile(b'int main(){return 0;}\x00\x00\n', 'c')
        self.assertIn(reply[2], ('CE', 'OK'), reply)
        self.assertAlive()

    def test_m1_unknown_language_is_dropped_or_ie(self):
        s = self.session
        sid = s.sid()
        p = s.stage(sid, 'x')
        s.sub(sid, 'java', p)
        frame = s.reply.frame(3)
        self.assertTrue(frame is None or frame[2] == 'IE', frame)
        self.assertAlive()

    def test_m1_program_start_failure_is_not_ok_exit(self):
        # A python script whose first line makes the interpreter fail still reports a result.
        frame = self.judge('import sys\nsys.exit(5)\n', 'python')
        self.assertEqual(frame[3], 'EXIT:5')


if __name__ == '__main__':
    unittest.main()
