"""Shared helpers for the M1 and M2 audit tests. They build on harness.py."""
import os
import signal
import sys
import time
import unittest
from pathlib import Path

sys.path.insert(0, os.path.dirname(__file__))
from harness import Session, leftovers  # noqa: E402

C_HEAD = '#define _GNU_SOURCE\n#include <stdio.h>\n#include <stdlib.h>\n#include <string.h>\n#include <unistd.h>\n#include <signal.h>\n#include <sys/resource.h>\n'
WAIT_RES_S = 20  # seconds to wait for one RES frame


class RunnerCase(unittest.TestCase):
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

    def build(self, source, lang='c', tl=2000, ml=262144):
        sid, reply = self.session.compile(source, lang, tl, ml)
        self.assertEqual(reply[:3], ['COMPILED', sid, 'OK'], reply)
        return sid

    def result(self, sid, test, data='', seconds=WAIT_RES_S):
        """Send RUN and return the RES frame for this test."""
        self.session.run(sid, test, data)
        return self.wait_res(test, seconds)

    def wait_res(self, test, seconds=WAIT_RES_S):
        end = time.monotonic() + seconds
        while time.monotonic() < end:
            frame = self.session.reply.frame(max(0.1, end - time.monotonic()))
            if frame == 'EOF':
                break
            if frame and frame[0] == 'RES' and frame[2] == str(test):
                return frame
        self.fail('no RES frame')

    def judge(self, source, lang='c', tl=2000, ml=262144, data=''):
        sid = self.build(source, lang, tl, ml)
        return self.result(sid, 1, data)

    def out(self, frame):
        return Path(frame[6]).read_bytes()

    def runner_children(self):
        """Direct children of the Runner as (pid, state, name)."""
        pid = self.session.p.pid
        found = []
        for task in Path(f'/proc/{pid}/task').iterdir():
            for child in (task / 'children').read_text().split():
                try:
                    st = Path(f'/proc/{child}/stat').read_text()
                    found.append((int(child), st.rsplit(')', 1)[1].split()[0], st.split('(')[1].rsplit(')')[0]))
                except OSError:
                    pass
        return found

    def fd_count(self):
        return len(os.listdir(f'/proc/{self.session.p.pid}/fd'))

    def assertAlive(self, note=''):
        time.sleep(0.2)
        self.assertTrue(self.session.alive(), f'Runner stopped: {note}')
