"""Shared helpers for the fault-injection tests of the Runner.

A FaultCase starts one Runner through a wrapper script. The wrapper sets
ulimits and PATH. Every process of a test carries one unique environment tag,
so the test finds leftover processes even after the Runner is dead.
Run: RUNNER=/path/to/sharunner-runner python3 <test file>
"""
import os
import signal
import stat
import sys
import tempfile
import time
import unittest
import uuid
from pathlib import Path

sys.path.insert(0, os.path.join(os.path.dirname(__file__), '..', 'adversarial'))
from harness import BIN, Session  # noqa: E402

SETTLE_S = 8          # seconds to wait for processes to end
RES_WAIT_S = 30       # seconds to wait for one reply frame
C_HEAD = ('#define _GNU_SOURCE\n#include <stdio.h>\n#include <stdlib.h>\n#include <string.h>\n'
          '#include <unistd.h>\n#include <signal.h>\n#include <fcntl.h>\n#include <errno.h>\n'
          '#include <sys/types.h>\n#include <sys/stat.h>\n#include <sys/wait.h>\n')
HELLO_C = '#include <stdio.h>\nint main(){puts("hi");return 0;}\n'
TAG_NAME = 'SHAFAULT_TAG'


def tagged_processes(tag, root=None):
    """Return (pid, state, comm) for every process that carries the tag.

    The Runner gives a program a minimal environment, so the tag is lost there.
    A process also counts when its working directory is inside the session root.
    """
    found = []
    needle = f'{TAG_NAME}={tag}'.encode()
    for d in Path('/proc').iterdir():
        if not d.name.isdigit():
            continue
        try:
            if needle not in (d / 'environ').read_bytes().split(b'\0'):
                cwd = os.readlink(d / 'cwd') if root else ''
                if not (root and cwd.startswith(str(root) + '/')):
                    continue
            st = (d / 'stat').read_text()
            found.append((int(d.name), st.rsplit(')', 1)[1].split()[0], st.split('(')[1].rsplit(')')[0]))
        except OSError:
            pass
    return found


def thread_count(pid):
    return len(os.listdir(f'/proc/{pid}/task'))


class FaultCase(unittest.TestCase):
    ulimits = ''          # shell text placed before exec of the Runner
    path_prepend = ''     # directory placed first in PATH
    stdin_pipe = True
    output_visible = True  # false when the run directory is in a private mount
    exec_line = None      # replaces the exec of the Runner in the wrapper. {BIN} marks the Runner path.

    def setUp(self):
        self.tag = uuid.uuid4().hex
        self.stash = []
        self.tmp = Path(tempfile.mkdtemp(prefix='shaflt', dir='/tmp'))
        self.saved_env = dict(os.environ)
        os.environ[TAG_NAME] = self.tag
        if self.path_prepend:
            os.environ['PATH'] = self.path_prepend + ':' + os.environ['PATH']
        wrapper = self.tmp / 'wrap.sh'
        line = (self.exec_line or 'exec "{BIN}" "$@"').replace('{BIN}', BIN)
        wrapper.write_text(f'#!/bin/bash\n{self.ulimits}\n{line}\n')
        wrapper.chmod(wrapper.stat().st_mode | stat.S_IXUSR)
        self.session = Session(stdin_pipe=self.stdin_pipe, bin=str(wrapper))
        self.s = self.session
        self.addCleanup(self.finish)

    def finish(self):
        self.session.stop()
        for pid, _, _ in tagged_processes(self.tag, self.session.root):
            try:
                os.kill(pid, signal.SIGKILL)
            except OSError:
                pass
        os.environ.clear()
        os.environ.update(self.saved_env)
        os.system(f'rm -rf "{self.tmp}" "{self.session.root}" 2>/dev/null')

    # ---- process checks -------------------------------------------------
    def helpers(self):
        """Tagged processes other than the Runner itself."""
        me = self.s.p.pid
        return [p for p in tagged_processes(self.tag, self.s.root) if p[0] != me]

    def settle(self, seconds=SETTLE_S):
        end = time.monotonic() + seconds
        while time.monotonic() < end:
            if not self.helpers():
                return []
            time.sleep(0.1)
        return self.helpers()

    def assertNoLeftovers(self, note=''):
        left = self.settle()
        self.assertEqual(left, [], f'leftover processes {note}')

    def fds(self):
        return len(os.listdir(f'/proc/{self.s.p.pid}/fd'))

    def threads(self):
        return thread_count(self.s.p.pid)

    def zombies(self):
        return [p for p in tagged_processes(self.tag, self.s.root) if p[1] == 'Z']

    # ---- protocol helpers -----------------------------------------------
    def sub_c(self, src=HELLO_C, lang='c', tl=2000, ml=262144):
        sid = self.s.sid()
        path = self.s.stage(sid, src)
        self.s.sub(sid, lang, path, tl, ml)
        return sid

    def reply_for(self, kind, sid, seconds=RES_WAIT_S, key=None):
        """Return the first reply frame of this kind for this id. Other frames wait in the stash."""
        def match(f):
            return f[0] == kind and f[1] == sid and (key is None or f[2] == key)
        for f in self.stash:
            if match(f):
                self.stash.remove(f)
                return f
        end = time.monotonic() + seconds
        while time.monotonic() < end:
            f = self.s.reply.frame(max(0.1, end - time.monotonic()))
            if f == 'EOF':
                break
            if f and match(f):
                return f
            if f:
                self.stash.append(f)
        self.fail(f'no {kind} for {sid}: {self.state()}')

    def state(self):
        """One line about the Runner, for failure messages."""
        if self.s.p.poll() is None:
            return 'Runner alive'
        err = b''
        try:
            err = self.s.p.stderr.read1(400)
        except (OSError, ValueError):
            pass
        return f'Runner ended with {self.s.p.returncode}: {err!r}'

    def compiled(self, sid, seconds=RES_WAIT_S):
        return self.reply_for('COMPILED', sid, seconds)

    def judge(self, src=HELLO_C, lang='c', tl=2000, ml=262144, data='', seconds=RES_WAIT_S):
        sid = self.sub_c(src, lang, tl, ml)
        c = self.compiled(sid, seconds)
        if c[2] != 'OK':
            return c, None
        self.s.run(sid, 1, data)
        return c, self.reply_for('RES', sid, seconds, '1')

    def custom(self, source, lang='c', stdin='', tl=2000, ml=262144):
        sid = self.s.sid()
        src = self.s.stage(sid, source, 'main')
        inp = self.s.stage(sid, stdin, 'input')
        self.s.control(f'CUSTOM|{sid}|{lang}|{src}|{inp}|{tl}|{ml}\n')
        return sid

    def custom_final(self, sid, seconds=RES_WAIT_S):
        end = time.monotonic() + seconds
        while time.monotonic() < end:
            f = self.s.ctl.frame(max(0.1, end - time.monotonic()))
            if f == 'EOF':
                break
            if f and f[0] in ('CUSTOM_RESULT', 'CUSTOM_CE') and f[1] == sid:
                return f
        self.fail(f'no CUSTOM final for {sid}: {self.state()}')

    def assertHealthy(self, note=''):
        """The Runner is alive and judges a fresh job correctly."""
        time.sleep(0.1)
        self.assertTrue(self.s.alive(), f'Runner dead: {note}')
        c, r = self.judge()
        self.assertEqual(c[2], 'OK', (note, c))
        self.assertEqual(r[3], 'EXIT:0', (note, r))
        if self.output_visible:
            self.assertEqual(Path(r[6]).read_text(), 'hi\n')
        sid = self.custom(HELLO_C)
        f = self.custom_final(sid)
        self.assertEqual(f[2], 'EXIT:0', (note, f))
