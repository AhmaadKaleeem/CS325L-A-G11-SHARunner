"""Regression tests for hostile or broken input to the Runner service.

Rule under test: no single bad frame, file or race may stop the Runner or
leave a peer without an answer. Each test names the finding it covers.
Run: RUNNER=/path/to/sharunner-runner python3 protocol_test.py
"""
import os
import signal
import sys
import time
import unittest
from pathlib import Path

sys.path.insert(0, os.path.dirname(__file__))
from harness import Session, children_of, leftovers  # noqa: E402

ECHO = '#include <iostream>\nint main(){std::string s; while(std::cin>>s) std::cout<<s<<"\\n";}\n'
COMPILERS = {'cc1', 'cc1plus', 'g++', 'gcc', 'as', 'ld', 'collect2'}
HEADER = '#define _GNU_SOURCE\n#include <stdio.h>\n#include <unistd.h>\n#include <signal.h>\n'


class RunnerCase(unittest.TestCase):
    def setUp(self):
        self.session = Session()
        self.addCleanup(self.finish)

    def finish(self):
        self.session.stop()
        for left in leftovers():
            if str(self.session.root) in left[3]:
                os.kill(int(left[0]), signal.SIGKILL)

    def assertAlive(self, note=''):
        time.sleep(0.2)
        error = '' if self.session.alive() else self.session.p.stderr.read().decode()
        self.assertTrue(self.session.alive(), f'Runner stopped: {note} {error}')


class SourceFiles(RunnerCase):
    """F4, F5: an unusable source must give IE and keep the service up."""

    def expect_ie(self, sid, source):
        self.session.sub(sid, 'cpp', source)
        self.assertEqual(self.session.reply.frame(3), ['COMPILED', sid, 'IE', '-'])
        self.assertAlive()

    def test_missing_source(self):
        sid = self.session.sid()
        self.expect_ie(sid, self.session.root / 'stage' / sid / 'nope.cpp')

    def test_unreadable_source(self):
        sid = self.session.sid()
        path = self.session.stage(sid, ECHO)
        os.chmod(path, 0)
        self.expect_ie(sid, path)

    def test_directory_source(self):
        sid = self.session.sid()
        path = self.session.root / 'stage' / sid / 'dir.cpp'
        path.mkdir(parents=True)
        self.expect_ie(sid, path)

    def test_fifo_source(self):
        sid = self.session.sid()
        path = self.session.root / 'stage' / sid / 'f.cpp'
        path.parent.mkdir(parents=True)
        os.mkfifo(path, 0o600)
        self.expect_ie(sid, path)

    def test_symlink_source_is_refused_silently(self):
        sid = self.session.sid()
        real = self.session.stage(sid, ECHO, 'real.cpp')
        os.symlink(real, real.parent / 'l.cpp')
        self.session.sub(sid, 'cpp', real.parent / 'l.cpp')
        self.assertIsNone(self.session.reply.frame(1))
        self.assertAlive()


class Duplicates(RunnerCase):
    """F6: a conflicting duplicate is dropped. The first request stays valid."""

    def test_conflicting_duplicate_run(self):
        sid, reply = self.session.compile(ECHO)
        self.assertEqual(reply[2], 'OK')
        self.session.run(sid, 1, '1 2\n')
        first = self.session.reply.frame(5)
        self.assertEqual(first[:3], ['RES', sid, '1'])
        other = self.session.test('other', 'x\n')
        self.session.wk(f'RUN|{sid}|1|{other}\n')
        self.assertAlive('conflicting RUN')

    def test_conflicting_duplicate_sub(self):
        sid, reply = self.session.compile(ECHO)
        self.session.wc(f'SUB|{sid}|cpp|{self.session.root}/stage/{sid}/a|2000|262144\n')
        self.assertAlive('conflicting SUB')
        self.session.run(sid, 1, 'q\n')
        self.assertEqual(self.session.reply.frame(5)[:3], ['RES', sid, '1'])


class RunWithoutProgram(RunnerCase):
    """F10: a RUN that cannot run gets an IE result, not silence."""

    def test_run_after_compile_error(self):
        sid, reply = self.session.compile('int main(){ syntax error }')
        self.assertEqual(reply[2], 'CE')
        self.session.run(sid, 1, 'a\n')
        frame = self.session.reply.frame(3)
        self.assertEqual(frame, ['RES', sid, '1', 'IE', '0', '0', '-'])

    def test_run_before_compiled(self):
        sid = self.session.sid()
        self.session.sub(sid, 'cpp', self.session.stage(sid, ECHO))
        self.session.run(sid, 1, 'a\n')
        frames = self.session.reply.all(8)
        results = [f for f in frames if f[0] == 'RES']
        self.assertEqual(len(results), 1, frames)
        self.assertEqual(results[0][3], 'IE')


class Backpressure(RunnerCase):
    """F4: many queued SUB frames must not exhaust file descriptors. Takes about 100 s."""

    @unittest.skipUnless(os.environ.get('ADVERSARIAL_SLOW'), 'set ADVERSARIAL_SLOW=1')
    def test_sub_burst_keeps_runner_alive(self):
        sid_source = self.session.stage(self.session.sid(0), 'int main(){}\n')
        count = 1100
        for k in range(1, count + 1):
            sid = self.session.sid(k)
            path = self.session.stage(sid, 'int main(){}\n')
            self.session.wc(f'SUB|{sid}|c|{path}|1000|65536\n')
        answered = set()
        deadline = time.monotonic() + 120
        while len(answered) < count and time.monotonic() < deadline:
            frame = self.session.reply.frame(10)
            if frame is None or frame == 'EOF':
                break
            if frame[0] == 'COMPILED':
                answered.add(frame[1])
        self.assertEqual(len(answered), count)
        self.assertTrue(self.session.alive())
        self.assertTrue(sid_source.exists())


class CancelRaces(RunnerCase):
    """F7, F11: cancel must be safe at any moment and must stop compilers."""

    def test_cancel_during_post_exit_cleanup(self):
        source = HEADER + ('int main(){ if(!fork()){ signal(SIGTERM,SIG_IGN); for(;;) pause(); }'
                           ' usleep(50000); puts("done"); return 0; }')
        for _ in range(int(os.environ.get('CANCEL_RACE_RUNS', '8'))):
            session = Session()
            self.addCleanup(session.stop)
            sid, reply = session.compile(source, 'c', 3000, 65536)
            self.assertEqual(reply[2], 'OK')
            session.run(sid, 1, '')
            time.sleep(0.25)
            session.control(f'CANCEL|{sid}|{"d" * 32}\n')
            session.reply.all(2)
            session.ctl.all(0.5)
            time.sleep(0.3)
            self.assertTrue(session.alive(), session.p.stderr.read().decode() if not session.alive() else '')
            session.stop()
            for left in leftovers():
                if str(session.root) in left[3]:
                    os.kill(int(left[0]), signal.SIGKILL)

    def test_cancel_during_compile_stops_compiler(self):
        sid = self.session.sid()
        heavy = '#include <unistd.h>\n' + ''.join(
            f'template<int N> struct F{i}{{ enum {{ v = F{i}<N-1>::v + 1 }}; }};'
            f' template<> struct F{i}<0>{{ enum {{ v = 0 }}; }}; int x{i} = F{i}<800>::v;\n'
            for i in range(60)) + 'int main(){}\n'
        self.session.sub(sid, 'cpp', self.session.stage(sid, heavy))
        time.sleep(0.5)
        self.session.control(f'CANCEL|{sid}|{"2" * 32}\n')
        events = self.session.ctl.all(1.0)
        self.assertTrue(any(e[0] == 'CLEANUP' and e[3] == 'CLEANED' for e in events), events)
        time.sleep(0.5)
        alive = [c for c in children_of(0) if c[4] in COMPILERS and self.compiler_of_session(c[0])]
        self.assertEqual(alive, [], 'compiler still running after CLEANED')
        self.assertEqual(self.session.reply.all(2), [], 'cancelled submission got a reply')

    def compiler_of_session(self, pid):
        try:
            return str(self.session.root).encode() in Path(f'/proc/{pid}/cmdline').read_bytes()
        except OSError:
            return False


if __name__ == '__main__':
    unittest.main(verbosity=2)
