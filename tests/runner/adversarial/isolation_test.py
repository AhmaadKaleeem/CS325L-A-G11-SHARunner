"""Tests that judged programs cannot harm the Runner or other jobs.

Covers F1 (program signals its helper or the Runner), F2 (fork bomb) and F3
(descendants that outlive the leader). Run: RUNNER=/path/to/runner python3 isolation_test.py
The Runner must start with process isolation. The tests fail if it is missing.
"""
import os
import signal
import sys
import time
import unittest

sys.path.insert(0, os.path.dirname(__file__))
from harness import Session, leftovers  # noqa: E402

H = '#define _GNU_SOURCE\n#include <stdio.h>\n#include <stdlib.h>\n#include <unistd.h>\n#include <signal.h>\n'
SLEEPER = H + 'int main(){ sleep(1); puts("other"); return 0; }'
# Read the parent pid of the program, as an attacker finds the helper and the Runner.
FIND_RUNNER = ('int runner(){ char p[64]; int a, pp = 0; char c; sprintf(p, "/proc/%d/stat", getppid());'
               ' FILE* f = fopen(p, "r"); if (f) { fscanf(f, "%d %*s %c %d", &a, &c, &pp); fclose(f); } return pp; }\n')
ATTACKS = {
    'kill_parent': 'int main(){ kill(getppid(), SIGKILL); sleep(1); puts("x"); }',
    'stop_parent': 'int main(){ kill(getppid(), SIGSTOP); sleep(1); puts("x"); }',
    'kill_runner': FIND_RUNNER + 'int main(){ int r = runner(); if (r > 1) kill(r, SIGKILL); sleep(1); puts("x"); }',
    'int_runner': FIND_RUNNER + 'int main(){ int r = runner(); if (r > 1) kill(r, SIGINT); sleep(1); puts("x"); }',
    'term_runner': FIND_RUNNER + 'int main(){ int r = runner(); if (r > 1) kill(r, SIGTERM); sleep(1); puts("x"); }',
}


class Isolation(unittest.TestCase):
    def setUp(self):
        self.session = Session()
        self.addCleanup(self.finish)

    def finish(self):
        self.session.stop()
        for left in leftovers():
            if str(self.session.root) in left[3]:
                os.kill(int(left[0]), signal.SIGKILL)

    def results(self, count, seconds=15):
        found = {}
        deadline = time.monotonic() + seconds
        while len(found) < count and time.monotonic() < deadline:
            frame = self.session.reply.frame(max(0.1, deadline - time.monotonic()))
            if frame is None or frame == 'EOF':
                break
            if frame[0] == 'RES':
                found[(frame[1], frame[2])] = frame
        return found

    def attack(self, name):
        s = self.session
        bad, reply = s.compile(H + ATTACKS[name], 'c', 2000, 65536)
        self.assertEqual(reply[2], 'OK', reply)
        good, reply = s.compile(SLEEPER, 'c', 3000, 65536)
        self.assertEqual(reply[2], 'OK', reply)
        s.run(good, 1, '')
        time.sleep(0.1)
        s.run(bad, 1, '')
        found = self.results(2)
        self.assertTrue(s.alive(), f'{name}: Runner stopped: {s.p.stderr.read().decode() if not s.alive() else ""}')
        self.assertIn((good, '1'), found, f'{name}: innocent job lost its result')
        self.assertEqual(found[(good, '1')][3], 'EXIT:0', found[(good, '1')])
        self.assertIn((bad, '1'), found, f'{name}: attacker got no result')
        return found[(bad, '1')]

    def test_fork_bomb_ends_with_the_deadline(self):
        s = self.session
        sid, reply = s.compile(H + 'int main(){ for(;;) fork(); }', 'c', 1000, 65536)
        self.assertEqual(reply[2], 'OK')
        started = time.monotonic()
        s.run(sid, 1, '')
        found = self.results(1, 20)
        elapsed = time.monotonic() - started
        self.assertIn((sid, '1'), found)
        self.assertEqual(found[(sid, '1')][3], 'TLE')
        # The wall limit is 3 s. Cleanup of 1500 tasks adds up to about 3 s on a loaded machine.
        self.assertLess(elapsed, 8)
        time.sleep(0.5)
        self.assertEqual([x for x in leftovers() if x[0] != str(s.p.pid) and (str(s.root) in x[3] or x[1] == 'Z')], [])
        self.assertTrue(s.alive())

    def test_descendant_dies_with_the_leader(self):
        s = self.session
        source = H + ('int main(){ if (!fork()) { signal(SIGTERM, SIG_IGN); signal(SIGHUP, SIG_IGN);'
                      ' sleep(30); _exit(0); } usleep(100000); puts("leader done"); return 0; }')
        sid, reply = s.compile(source, 'c', 1000, 65536)
        self.assertEqual(reply[2], 'OK')
        started = time.monotonic()
        s.run(sid, 1, '')
        found = self.results(1, 10)
        self.assertEqual(found[(sid, '1')][3], 'EXIT:0')
        self.assertLess(time.monotonic() - started, 2)
        time.sleep(0.3)
        self.assertEqual([x for x in leftovers() if x[1] != 'Z' and 'sleep' in x[3]], [])


def attack_test(name):
    def test(self):
        result = self.attack(name)
        self.assertTrue(result[3].startswith('EXIT:'), f'{name}: {result}')
    return test


for _name in ATTACKS:
    setattr(Isolation, f'test_{_name}_does_nothing', attack_test(_name))


if __name__ == '__main__':
    unittest.main(verbosity=2)
