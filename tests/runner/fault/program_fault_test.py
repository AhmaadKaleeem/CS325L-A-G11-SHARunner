"""Hostile and odd judged programs, and a wall clock that jumps.

Each case needs a correct terminal verdict, a live Runner, no leftover process,
no zombie and no fd or thread leak, then a correct verdict for the next job.
Run: RUNNER=/path/to/sharunner-runner python3 program_fault_test.py
"""
import os
import subprocess
import tempfile
import time
import unittest
from pathlib import Path

from fault_common import FaultCase, HELLO_C, C_HEAD, BIN

ROOT_FROM_CWD = ('static void root_of(char*r){char c[4096];if(!getcwd(c,sizeof c))exit(9);'
                 'char*p=strstr(c,"/run/");if(!p)exit(8);*p=0;strcpy(r,c);}\n')


class Programs(FaultCase):
    def verdict(self, src, tl=2000, lang='c', data=''):
        c, r = self.judge(src, lang, tl=tl, data=data)
        self.assertEqual(c[2], 'OK', c)
        return r

    def after(self, note):
        self.assertTrue(self.s.alive(), note)
        self.assertNoLeftovers(note)
        self.assertEqual(self.zombies(), [], note)
        self.assertHealthy(note)

    def test_closes_stdout_and_stderr(self):
        r = self.verdict(C_HEAD + 'int main(){close(1);close(2);fprintf(stdout,"lost\\n");fflush(stdout);return 0;}\n')
        self.assertEqual(r[3], 'EXIT:0')
        self.assertEqual(Path(r[6]).read_bytes(), b'')
        self.after('closed stdout')

    def test_writes_only_to_stderr(self):
        r = self.verdict(C_HEAD + 'int main(){for(int i=0;i<2000;i++)fprintf(stderr,"error line %d\\n",i);return 0;}\n')
        self.assertEqual(r[3], 'EXIT:0')
        self.assertEqual(Path(r[6]).read_bytes(), b'')
        self.after('stderr only')

    def test_reads_stdin_forever(self):
        r = self.verdict(C_HEAD + 'int main(){char b[4096];for(;;)read(0,b,sizeof b);}\n', tl=600, data='x' * 100000)
        self.assertEqual(r[3], 'TLE')
        self.after('stdin loop')

    def test_closes_stdin_and_spins(self):
        r = self.verdict(C_HEAD + 'int main(){close(0);for(;;);}\n', tl=500)
        self.assertEqual(r[3], 'TLE')
        self.after('closed stdin')

    def test_daemon_that_outlives_the_program(self):
        src = C_HEAD + ('int main(){if(!fork()){setsid();signal(SIGTERM,SIG_IGN);signal(SIGHUP,SIG_IGN);'
                        'close(0);close(1);close(2);for(int i=3;i<64;i++)close(i);sleep(600);_exit(0);}'
                        'usleep(200000);puts("parent");return 0;}\n')
        r = self.verdict(src, tl=3000)
        self.assertEqual(r[3], 'EXIT:0')
        self.after('daemon')

    def test_daemon_that_outlives_a_custom_run(self):
        src = C_HEAD + ('int main(){if(!fork()){setsid();signal(SIGTERM,SIG_IGN);sleep(600);_exit(0);}'
                        'return 0;}\n')
        f = self.custom_final(self.custom(src))
        self.assertEqual(f[2], 'EXIT:0')
        self.after('custom daemon')

    def test_daemon_that_double_forks_and_changes_directory(self):
        src = C_HEAD + ('int main(){if(!fork()){if(!fork()){setsid();chdir("/");signal(SIGTERM,SIG_IGN);'
                        'sleep(600);_exit(0);}_exit(0);}wait(0);return 0;}\n')
        r = self.verdict(src, tl=3000)
        self.assertEqual(r[3], 'EXIT:0')
        self.after('double fork')

    def test_many_children_still_running_at_exit(self):
        src = C_HEAD + 'int main(){for(int i=0;i<50;i++)if(!fork()){sleep(600);_exit(0);}return 0;}\n'
        r = self.verdict(src, tl=3000)
        self.assertEqual(r[3], 'EXIT:0')
        self.after('50 children')

    def test_setsid_setpgid_then_spin(self):
        r = self.verdict(C_HEAD + 'int main(){setsid();setpgid(0,0);for(;;);}\n', tl=500)
        self.assertEqual(r[3], 'TLE')
        self.after('setsid then spin')

    def test_unshare_namespaces_then_sleep(self):
        src = C_HEAD + '#include <sched.h>\nint main(){int a=unshare(CLONE_NEWUSER);int b=unshare(CLONE_NEWNS);int c=unshare(CLONE_NEWPID);int d=unshare(CLONE_NEWNET);sleep(600);return a+b+c+d;}\n'
        r = self.verdict(src, tl=700)
        self.assertEqual(r[3], 'TLE')
        self.after('unshare')

    def test_chroot_mount_ptrace_calls_end_with_a_verdict(self):
        src = C_HEAD + ('#include <sys/mount.h>\n#include <sys/ptrace.h>\n#include <sched.h>\n'
                        'int main(){chroot("/tmp");unshare(CLONE_NEWNS);mount("none","/tmp","tmpfs",0,0);'
                        'mount(0,"/",0,MS_REMOUNT|MS_RDONLY,0);ptrace(PTRACE_TRACEME,0,0,0);'
                        'ptrace(PTRACE_ATTACH,1,0,0);ptrace(PTRACE_ATTACH,getppid(),0,0);'
                        'for(;;);}\n')
        r = self.verdict(src, tl=800)
        self.assertIn(r[3], ('TLE', 'EXIT:0') + tuple('SIG:%d' % n for n in range(1, 32)), r)
        self.assertNotEqual(r[3], 'IE')
        self.after('chroot mount ptrace')

    def test_ptrace_attach_to_helper_does_not_break_the_verdict(self):
        src = C_HEAD + ('#include <sys/ptrace.h>\nint main(){long a=ptrace(PTRACE_ATTACH,getppid(),0,0);'
                        'long b=ptrace(PTRACE_ATTACH,1,0,0);usleep(300000);printf("%ld %ld\\n",a,b);return 0;}\n')
        r = self.verdict(src, tl=3000)
        self.assertEqual(r[3], 'EXIT:0', r)
        self.after('ptrace attach')

    def test_sensitive_devices_cannot_be_opened(self):
        src = C_HEAD + ('int main(){const char*n[]={"/dev/mem","/dev/kmem","/dev/port","/proc/kcore","/proc/kmsg","/proc/sysrq-trigger"};'
                        'for(int i=0;i<6;i++){int f=open(n[i],O_RDWR);printf("%s %s\\n",n[i],f>=0?"OPEN":"DENIED");}'
                        'int f=open("/proc/1/environ",O_RDONLY);printf("proc1 %s\\n",f>=0?"OPEN":"DENIED");return 0;}\n')
        r = self.verdict(src)
        self.assertEqual(r[3], 'EXIT:0')
        text = Path(r[6]).read_text()
        for name in ('/dev/mem', '/dev/kmem', '/dev/port', '/proc/kcore', '/proc/kmsg', '/proc/sysrq-trigger'):
            self.assertIn(f'{name} DENIED', text)
        self.after('devices')

    def test_BUG_program_can_open_the_runner_fifos(self):
        src = C_HEAD + ROOT_FROM_CWD + ('int main(){char r[4096],p[4200];root_of(r);const char*n[]={"contest_to_runner.fifo","checker_to_runner.fifo","runner_to_checker.fifo"};'
                                       'for(int i=0;i<3;i++){snprintf(p,sizeof p,"%s/%s",r,n[i]);int f=open(p,i<2?O_WRONLY|O_NONBLOCK:O_RDONLY|O_NONBLOCK);'
                                       'printf("%s %s\\n",n[i],f>=0?"OPEN":"DENIED");}return 0;}\n')
        r = self.verdict(src)
        self.assertEqual(r[3], 'EXIT:0')
        text = Path(r[6]).read_text()
        self.assertNotIn('OPEN', text, text)

    def test_BUG_program_can_read_the_stage_directory_of_another_id(self):
        victim = self.s.sid(900)
        self.s.stage(victim, 'SECRET-SOURCE-OF-ANOTHER-STUDENT')
        src = C_HEAD + ROOT_FROM_CWD + ('int main(){char r[4096],p[4300];root_of(r);snprintf(p,sizeof p,"%s/stage/' + victim + '/a",r);'
                                       'int f=open(p,O_RDONLY);printf("%s\\n",f>=0?"OPEN":"DENIED");return 0;}\n')
        r = self.verdict(src)
        self.assertEqual(r[3], 'EXIT:0')
        self.assertNotIn('OPEN', Path(r[6]).read_text())

    def test_program_cannot_read_a_runner_descriptor_through_proc(self):
        src = C_HEAD + ('#include <dirent.h>\nint main(){char p[256],t[256];int n=0;DIR*d=opendir("/proc");struct dirent*e;'
                        'while((e=readdir(d))){if(e->d_name[0]<48||e->d_name[0]>57)continue;snprintf(p,sizeof p,"/proc/%s/comm",e->d_name);'
                        'FILE*f=fopen(p,"r");if(!f)continue;if(fgets(t,sizeof t,f)&&strstr(t,"sharunner")){fclose(f);'
                        'for(int k=3;k<20;k++){snprintf(p,sizeof p,"/proc/%s/fd/%d",e->d_name,k);int g=open(p,O_RDWR|O_NONBLOCK);if(g>=0)n++;}}else fclose(f);}'
                        'printf("%d\\n",n);return 0;}\n')
        r = self.verdict(src)
        self.assertEqual(r[3], 'EXIT:0')
        self.assertEqual(Path(r[6]).read_text().strip(), '0', 'a program opened a descriptor of the Runner')

    def test_judged_output_over_8_mib_is_reported_as_IE(self):
        # By design a judged run reports IE. Only the custom Run Code path reports OLE.
        src = C_HEAD + 'int main(){char b[65536];memset(b,66,sizeof b);for(int i=0;i<4096;i++)write(1,b,sizeof b);return 0;}\n'
        r = self.verdict(src, tl=5000)
        self.assertEqual(r[3], 'IE', r)
        self.after('output flood')

    def test_output_flood_keeps_the_runner_and_leaves_nothing(self):
        src = C_HEAD + 'int main(){char b[65536];memset(b,66,sizeof b);for(int i=0;i<4096;i++)write(1,b,sizeof b);return 0;}\n'
        r = self.verdict(src, tl=5000)
        self.assertIn(r[3], ('OLE', 'IE'), r)
        self.after('output flood')

    def test_program_segfaults_aborts_and_divides_by_zero(self):
        for body, sig in (('*(volatile int*)0=1;', 11), ('abort();', 6), ('volatile int a=1,b=0;int c=a/b;return c;', 8), ('raise(SIGKILL);', 9)):
            r = self.verdict(C_HEAD + 'int main(){' + body + 'return 0;}\n')
            self.assertEqual(r[3], f'SIG:{sig}', (body, r))
        self.after('crashes')

    def test_program_resets_its_own_limits(self):
        src = C_HEAD + ('#include <sys/resource.h>\nint main(){struct rlimit l={RLIM_INFINITY,RLIM_INFINITY};'
                        'setrlimit(RLIMIT_CPU,&l);setrlimit(RLIMIT_AS,&l);for(;;);}\n')
        r = self.verdict(src, tl=600)
        self.assertEqual(r[3], 'TLE')
        self.after('rlimit reset')

    def test_program_ignores_sigterm_and_sigxcpu(self):
        src = C_HEAD + 'int main(){signal(SIGTERM,SIG_IGN);signal(SIGXCPU,SIG_IGN);signal(SIGINT,SIG_IGN);for(;;);}\n'
        r = self.verdict(src, tl=500)
        self.assertEqual(r[3], 'TLE')
        self.after('ignore signals')

    def test_program_blocks_all_signals(self):
        src = C_HEAD + 'int main(){sigset_t s;sigfillset(&s);sigprocmask(SIG_BLOCK,&s,0);for(;;);}\n'
        r = self.verdict(src, tl=500)
        self.assertEqual(r[3], 'TLE')
        self.after('blocked signals')

    def test_program_in_uninterruptible_wait_on_a_pipe(self):
        src = C_HEAD + 'int main(){int p[2];pipe(p);char c;read(p[0],&c,1);return 0;}\n'
        r = self.verdict(src, tl=500)
        self.assertEqual(r[3], 'TLE')
        self.after('pipe wait')

    def test_python_program_with_daemon_thread_and_subprocess(self):
        src = 'import subprocess,os\nsubprocess.Popen(["sleep","600"],start_new_session=True)\nprint("ok")\n'
        r = self.verdict(src, tl=3000, lang='python')
        self.assertEqual(r[3], 'EXIT:0')
        self.after('python daemon')

    def test_threads_leak_nothing(self):
        self.assertHealthy('warm up')
        base_fds, base_threads = self.fds(), self.threads()
        for _ in range(10):
            self.judge()
        self.assertEqual(self.zombies(), [])
        self.assertLessEqual(self.fds(), base_fds + 1)
        self.assertLessEqual(self.threads(), base_threads + 1)


# ---- clock jumps -----------------------------------------------------------------------
SHIM_C = r'''
#define _GNU_SOURCE
#include <dlfcn.h>
#include <time.h>
#include <sys/time.h>
static time_t jump(void){ static time_t t0 = 0; struct timespec n; int (*real)(clockid_t, struct timespec*) = dlsym(RTLD_NEXT, "clock_gettime"); real(CLOCK_MONOTONIC, &n); if(!t0) t0 = n.tv_sec; return (n.tv_sec - t0 > 2) ? (SHIFT) : 0; }
int clock_gettime(clockid_t c, struct timespec *ts){ int (*real)(clockid_t, struct timespec*) = dlsym(RTLD_NEXT, "clock_gettime"); int r = real(c, ts); if (c == CLOCK_REALTIME || c == CLOCK_REALTIME_COARSE) ts->tv_sec += jump(); return r; }
int gettimeofday(struct timeval *tv, void *tz){ int (*real)(struct timeval*, void*) = dlsym(RTLD_NEXT, "gettimeofday"); int r = real(tv, tz); if (tv) tv->tv_sec += jump(); return r; }
time_t time(time_t *out){ struct timespec ts; clock_gettime(CLOCK_REALTIME, &ts); if (out) *out = ts.tv_sec; return ts.tv_sec; }
'''


def _sanitized_runner():
    """A sanitizer runtime must load first, so an LD_PRELOAD shim kills the Runner."""
    out = subprocess.run(['ldd', BIN], capture_output=True, text=True).stdout
    return 'libasan' in out or 'libtsan' in out


@unittest.skipIf(_sanitized_runner(), "an LD_PRELOAD shim cannot load before the sanitizer runtime")
class ClockJump(FaultCase):
    SHIFT = '(time_t)315360000'      # ten years forward
    shim_dir = None

    def setUp(self):
        d = Path(tempfile.mkdtemp(prefix='shashim'))
        type(self).shim_dir = d
        (d / 'shim.c').write_text(SHIM_C.replace('SHIFT', self.SHIFT))
        subprocess.check_call(['gcc', '-shared', '-fPIC', '-O1', '-o', str(d / 'shim.so'), str(d / 'shim.c'), '-ldl'])
        type(self).exec_line = f'export LD_PRELOAD={d}/shim.so; exec "{{BIN}}" "$@"'
        super().setUp()
        self.addCleanup(lambda: subprocess.call(['rm', '-rf', str(d)]))

    def test_wall_clock_jump_does_not_change_verdicts(self):
        self.assertHealthy('before the jump')
        time.sleep(3.0)    # the shim shifts REALTIME after two seconds
        sleeper = C_HEAD + 'int main(){usleep(1200000);puts("hi");return 0;}\n'
        spin = C_HEAD + 'int main(){for(;;);}\n'
        c, r = self.judge(sleeper, tl=600)
        self.assertEqual(r[3], 'EXIT:0', 'a sleeping program uses no CPU, so it must not be TLE')
        c, r = self.judge(spin, tl=500)
        self.assertEqual(r[3], 'TLE')
        self.assertLess(int(r[4]), 3000)
        self.assertHealthy('after the jump')


class ClockJumpBack(ClockJump):
    SHIFT = '(time_t)-315360000'


if __name__ == '__main__':
    unittest.main(verbosity=2)
