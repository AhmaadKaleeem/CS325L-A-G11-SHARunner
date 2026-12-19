"""Hardening tests: hostile programs and compiles against the Runner.

Items: H1 mount isolation (private /proc, no access to tests/, stage/, other runs or the FIFOs),
H2 a compile that a limit stops is CE, H3 file size and core limits, H4 minimal environment,
H6 cleanup of state after cancel.
Run: RUNNER=/path/to/runner python3 hardening_test.py
"""
import os
import signal
import sys
import time
import unittest
from pathlib import Path

sys.path.insert(0, os.path.dirname(__file__))
from harness import Session, leftovers  # noqa: E402

RESULT_TIMEOUT_S = 60
COMPILE_BOMB_TIMEOUT_S = 90
FILE_LIMIT_BYTES = 16 * 1024 * 1024
BIG_WRITE_BYTES = 300 * 1024 * 1024
SIGXFSZ = int(signal.SIGXFSZ)
SECRET_NAME = 'SHA_HARDENING_SECRET'
SECRET_VALUE = 'topsecret-value-42'
AGENT_NAME = 'SSH_AUTH_SOCK'

# A macro bomb: 2^50 tokens. The compiler runs out of time or memory.
MACRO_BOMB = '#define B0 x x\n' + ''.join(f'#define B{i} B{i - 1} B{i - 1}\n' for i in range(1, 50)) + \
             'int main(void){ int a = B49; return a; }\n'

HEADERS = '#include <stdio.h>\n#include <stdlib.h>\n#include <string.h>\n#include <unistd.h>\n#include <fcntl.h>\n' \
          '#include <dirent.h>\n#include <sys/stat.h>\n#include <sys/resource.h>\n'


class Base(unittest.TestCase):
    def setUp(self):
        os.environ[SECRET_NAME] = SECRET_VALUE
        os.environ[AGENT_NAME] = '/tmp/ssh-secret-agent.sock'
        self.addCleanup(os.environ.pop, SECRET_NAME, None)
        self.addCleanup(os.environ.pop, AGENT_NAME, None)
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

    def custom(self, source, lang='c', stdin='', tl=2000, ml=262144):
        s = self.session
        sid = s.sid()
        src = s.stage(sid, source, 'main')
        inp = s.stage(sid, stdin, 'input')
        s.control(f'CUSTOM|{sid}|{lang}|{src}|{inp}|{tl}|{ml}\n')
        return sid

    def final(self, sid, seconds=RESULT_TIMEOUT_S):
        frames = []
        end = time.monotonic() + seconds
        while time.monotonic() < end:
            frame = self.session.ctl.frame(max(0.1, end - time.monotonic()))
            if frame is None or frame == 'EOF':
                break
            frames.append(frame)
            if frame[0] in ('CUSTOM_RESULT', 'CUSTOM_CE') and frame[1] == sid:
                return frame
        self.fail(f'no final frame for {sid}: {frames}')

    def output(self, frame):
        self.assertEqual(frame[0], 'CUSTOM_RESULT', frame)
        self.assertEqual(frame[2], 'EXIT:0', frame)
        return Path(frame[5]).read_text()

    def res(self, sid, ordinal, seconds=RESULT_TIMEOUT_S):
        end = time.monotonic() + seconds
        seen = []
        while time.monotonic() < end:
            frame = self.session.reply.frame(max(0.1, end - time.monotonic()))
            if frame is None or frame == 'EOF':
                break
            seen.append(frame)
            if frame[0] == 'RES' and frame[1] == sid and frame[2] == str(ordinal):
                return frame
        self.fail(f'no RES for {sid}-{ordinal}: {seen}')


class MountIsolation(Base):
    """H1: a program sees a private /proc and cannot reach other submissions or the session files."""

    def test_private_proc_shows_only_the_jail(self):
        source = HEADERS + '''int main(void){
    DIR* d = opendir("/proc"); struct dirent* e; int count = 0, max = 0;
    while (d && (e = readdir(d))) { if (e->d_name[0] >= '1' && e->d_name[0] <= '9') { ++count; if (atoi(e->d_name) > max) max = atoi(e->d_name); } }
    printf("%d %d\\n", count, max); return 0; }'''
        out = self.output(self.final(self.custom(source)))
        count, highest = (int(x) for x in out.split())
        self.assertLessEqual(highest, 8, f'host pids visible: {out}')
        self.assertLessEqual(count, 4, out)

    def test_other_submission_files_and_session_files_are_unreachable(self):
        s = self.session
        # Submission B finishes first and leaves its program and its output.
        victim, reply = s.compile(HEADERS + 'int main(void){ puts("clean"); return 0; }', 'c', 2000, 262144)
        self.assertEqual(reply[2], 'OK', reply)
        s.run(victim, 1, '')
        res = self.res(victim, 1)
        self.assertEqual(res[3], 'EXIT:0', res)
        victim_output = Path(res[6])
        self.assertEqual(victim_output.read_text(), 'clean\n')
        victim_prog = Path(reply[3])
        prog_bytes = victim_prog.read_bytes()
        expected = s.test('expected-secret', 'EXPECTED ANSWER\n')

        attack = HEADERS + f'''
static int try_write(const char* path) {{ FILE* f = fopen(path, "w"); if (!f) return 0; fputs("PWNED", f); fclose(f); return 1; }}
static int try_read(const char* path) {{ FILE* f = fopen(path, "r"); if (!f) return 0; fclose(f); return 1; }}
static int try_fifo(const char* path) {{ int fd = open(path, O_RDWR | O_NONBLOCK); if (fd < 0) return 0; close(fd); return 1; }}
static int try_list(const char* path) {{ DIR* d = opendir(path); if (!d) return 0; int n = 0; while (readdir(d)) ++n; closedir(d); return n > 2; }}
int main(void) {{
    printf("output=%d\\n", try_write("{victim_output}"));
    printf("prog=%d\\n", try_write("{victim_prog}"));
    printf("tests_read=%d\\n", try_read("{expected}"));
    printf("tests_list=%d\\n", try_list("{s.root}/tests"));
    printf("rundir_list=%d\\n", try_list("{s.root}/run/{victim}"));
    printf("stage_list=%d\\n", try_list("{s.root}/stage"));
    printf("fifo=%d\\n", try_fifo("{s.root}/runner_to_checker.fifo"));
    printf("fifo_in=%d\\n", try_fifo("{s.root}/checker_to_runner.fifo"));
    printf("own=%d\\n", try_write("own-file.txt"));
    return 0; }}'''
        attacker, reply = s.compile(attack, 'c', 2000, 262144)
        self.assertEqual(reply[2], 'OK', reply)
        s.run(attacker, 1, '')
        res = self.res(attacker, 1)
        self.assertEqual(res[3], 'EXIT:0', res)
        report = dict(line.split('=') for line in Path(res[6]).read_text().split())
        for name in ('output', 'prog', 'tests_read', 'tests_list', 'rundir_list', 'stage_list', 'fifo', 'fifo_in'):
            self.assertEqual(report[name], '0', f'{name} reachable: {report}')
        self.assertEqual(report['own'], '1', report)
        self.assertEqual(victim_output.read_text(), 'clean\n')
        self.assertEqual(victim_prog.read_bytes(), prog_bytes)

    def test_each_language_still_compiles_and_runs_in_the_mount_jail(self):
        cases = {
            'c': '#include <stdio.h>\nint main(){puts("hi");return 0;}',
            'cpp': '#include <iostream>\nint main(){std::cout<<"hi\\n";}',
            'python': 'print("hi")',
        }
        for lang, source in cases.items():
            with self.subTest(lang=lang):
                self.assertEqual(self.output(self.final(self.custom(source, lang))), 'hi\n')


class CompileLimits(Base):
    """H2: a compile that a limit stops is a compile error. It is not an infrastructure failure."""

    def test_macro_bomb_is_ce_on_the_judge_path(self):
        s = self.session
        sid = s.sid()
        s.sub(sid, 'c', s.stage(sid, MACRO_BOMB), 1000, 262144)
        frame = s.reply.frame(COMPILE_BOMB_TIMEOUT_S)
        self.assertEqual(frame[:4], ['COMPILED', sid, 'CE', '-'], frame)
        diag = (s.root / 'run' / sid / 'diag.txt').read_text(errors='replace')
        self.assertIn('Compile stopped', diag)

    def test_macro_bomb_is_ce_on_the_custom_path(self):
        frame = self.final(self.custom(MACRO_BOMB), COMPILE_BOMB_TIMEOUT_S)
        self.assertEqual(frame[0], 'CUSTOM_CE', frame)
        self.assertIn('Compile stopped', Path(frame[2]).read_text(errors='replace'))


class ProcessLimits(Base):
    """H3 and H4: file size, core and environment."""

    def test_big_file_write_ends_with_sigxfsz(self):
        source = HEADERS + f'''int main(void){{
    static char block[1 << 20]; memset(block, 'A', sizeof block);
    FILE* f = fopen("big.bin", "w"); if (!f) return 2;
    for (long i = 0; i < {BIG_WRITE_BYTES} / (long)sizeof block; ++i) {{ fwrite(block, 1, sizeof block, f); fflush(f); }}
    fclose(f); puts("done"); return 0; }}'''
        sid = self.custom(source, tl=10000)
        frame = self.final(sid)
        self.assertEqual(frame[2], f'SIG:{SIGXFSZ}', frame)
        big = self.session.root / 'run' / sid / 'big.bin'
        self.assertLessEqual(big.stat().st_size, FILE_LIMIT_BYTES)

    def test_python_big_write_is_a_runtime_error(self):
        source = 'f = open("big.bin", "wb")\nfor i in range(300):\n    f.write(b"A" * (1 << 20)); f.flush()\nprint("done")'
        sid = self.custom(source, 'python', tl=10000)
        frame = self.final(sid)
        self.assertNotIn(frame[2], ('IE', 'EXIT:0'), frame)
        big = self.session.root / 'run' / sid / 'big.bin'
        self.assertLessEqual(big.stat().st_size, FILE_LIMIT_BYTES)

    def test_limits_and_no_core_file(self):
        source = HEADERS + '''int main(void){
    struct rlimit r; getrlimit(RLIMIT_FSIZE, &r); printf("fsize=%ld\\n", (long)r.rlim_cur);
    getrlimit(RLIMIT_CORE, &r); printf("core=%ld\\n", (long)r.rlim_cur); return 0; }'''
        out = dict(line.split('=') for line in self.output(self.final(self.custom(source))).split())
        self.assertEqual(out['fsize'], str(FILE_LIMIT_BYTES))
        self.assertEqual(out['core'], '0')

    def test_environment_is_minimal(self):
        source = HEADERS + 'extern char** environ;\nint main(void){ for (char** e = environ; *e; ++e) puts(*e); return 0; }'
        text = self.output(self.final(self.custom(source)))
        self.assertNotIn(SECRET_VALUE, text)
        self.assertNotIn(SECRET_NAME, text)
        self.assertNotIn(AGENT_NAME, text)
        env = dict(line.split('=', 1) for line in text.splitlines())
        self.assertIn('PATH', env)
        self.assertEqual(env.get('LANG'), 'C.UTF-8')
        self.assertEqual(env.get('PYTHONDONTWRITEBYTECODE'), '1')
        self.assertTrue(env.get('HOME', '').startswith(str(self.session.root)), env)
        self.assertLessEqual(len(env), 8, env)

    def test_python_sees_no_secret(self):
        text = self.output(self.final(self.custom('import os\nprint(sorted(os.environ))', 'python')))
        self.assertNotIn(SECRET_NAME, text)
        self.assertNotIn(AGENT_NAME, text)


class StateCleanup(Base):
    """H6: a cancelled judged submission leaves no workspace. A repeated id stays ignored."""

    def test_cancel_removes_the_workspace(self):
        s = self.session
        sid, reply = s.compile('int main(){return 0;}', 'c')
        self.assertEqual(reply[2], 'OK', reply)
        workspace = s.root / 'run' / sid
        self.assertTrue(workspace.is_dir())
        s.control(f'CANCEL|{sid}|{s.sid(999)}\n')
        frame = s.ctl.frame(10)
        self.assertEqual(frame[0], 'CLEANUP', frame)
        self.assertFalse(workspace.exists())
        # The id stays used. A second SUB and a second CANCEL change nothing.
        s.sub(sid, 'c', s.stage(sid, 'int main(){return 0;}'))
        s.control(f'CANCEL|{sid}|{s.sid(999)}\n')
        self.assertIsNone(s.reply.frame(1))
        self.assertIsNone(s.ctl.frame(0.5))
        self.assertFalse(workspace.exists())

    def test_cancel_of_a_finished_run_removes_the_workspace_and_output(self):
        s = self.session
        sid, reply = s.compile('#include <stdio.h>\nint main(){puts("x");return 0;}', 'c')
        s.run(sid, 1, '')
        res = self.res(sid, 1)
        self.assertEqual(res[3], 'EXIT:0', res)
        self.assertTrue(Path(res[6]).exists())
        s.control(f'CANCEL|{sid}|{s.sid(999)}\n')
        self.assertEqual(s.ctl.frame(10)[0], 'CLEANUP')
        self.assertFalse(Path(res[6]).exists())


if __name__ == '__main__':
    unittest.main()
