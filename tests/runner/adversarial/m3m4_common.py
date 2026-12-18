"""Shared helpers for the M3 and M4 adversarial tests."""
import os, signal, sys, time
from pathlib import Path
sys.path.insert(0, os.path.dirname(__file__))
from harness import BIN, Session, leftovers, children_of  # noqa: E402,F401

C = '#define _GNU_SOURCE\n#include <stdio.h>\n#include <stdlib.h>\n#include <string.h>\n#include <signal.h>\n#include <time.h>\n#include <unistd.h>\n#include <sys/wait.h>\n'


class RunnerCase:
    """Mixin. Starts one Runner for each test and removes stray processes."""
    def setUp(self):
        self.session = Session()
        self.addCleanup(self.finish)

    def finish(self):
        self.session.stop()
        for left in leftovers():
            if str(self.session.root) in left[3]:
                try: os.kill(int(left[0]), signal.SIGKILL)
                except OSError: pass

    def pid(self): return self.session.p.pid

    def threads(self):
        out = {}
        for t in Path(f'/proc/{self.pid()}/task').iterdir():
            try: out[int(t.name)] = (t / 'comm').read_text().strip()
            except OSError: pass
        return out

    def fd_count(self): return len(os.listdir(f'/proc/{self.pid()}/fd'))

    def zombie_children(self):
        return [c for c in children_of(self.pid()) if c[3] == 'Z' and c[1] == self.pid()]

    def build(self, source, lang='c', tl=1000, ml=65536):
        sid, reply = self.session.compile(source, lang, tl, ml)
        self.assertEqual(reply[2], 'OK', reply)
        return sid

    def results(self, count, seconds=20):
        """Collect count RES frames. Return them keyed by test number."""
        got, end = {}, time.monotonic() + seconds
        while len(got) < count and time.monotonic() < end:
            f = self.session.reply.frame(max(0.1, end - time.monotonic()))
            if f and f[0] == 'RES':
                self.assertNotIn(f[2], got, f'duplicate RES {f}')
                got[f[2]] = (f, time.monotonic())
        self.assertEqual(len(got), count, got)
        return got

    def judge(self, source, lang='c', tl=1000, ml=65536, seconds=20):
        sid = self.build(source, lang, tl, ml)
        t0 = time.monotonic()
        self.session.run(sid, 1, '')
        f, t = self.results(1, seconds)['1']
        return f, t - t0
