"""M4 adversarial tests: dispatcher thread, monitor thread, 256 KiB stack, /proc sampling.
Run: RUNNER=/path/to/sharunner-runner python3 m3m4_threads_test.py
"""
import os, re, signal, sys, time, unittest
from pathlib import Path
sys.path.insert(0, os.path.dirname(__file__))
from m3m4_common import C, RunnerCase, leftovers  # noqa: E402

STACK_BYTES = 256 * 1024
PAGE_BYTES = 4096


def stack_span(pid, tid):
    """Bytes of the mapping run that holds the stack pointer of the thread (guard page included)."""
    fields = Path(f'/proc/{pid}/task/{tid}/syscall').read_text().split()
    if fields[0] == 'running' or len(fields) < 3: return None
    sp = int(fields[-2], 16)
    maps = []
    for line in Path(f'/proc/{pid}/maps').read_text().splitlines():
        a, b = line.split()[0].split('-')
        maps.append((int(a, 16), int(b, 16), line.split()[1], len(line.split()) > 5))
    i = next((k for k, m in enumerate(maps) if m[0] <= sp < m[1]), None)
    if i is None: return None
    lo, hi = i, i
    while lo > 0 and maps[lo - 1][1] == maps[lo][0] and not maps[lo - 1][3] and maps[lo - 1][2].startswith('---'): lo -= 1
    while hi + 1 < len(maps) and maps[hi + 1][0] == maps[hi][1] and not maps[hi + 1][3] and maps[hi + 1][2].startswith('---'): hi += 1
    return maps[hi][1] - maps[lo][0]


class Threads(RunnerCase, unittest.TestCase):
    def test_monitor_thread_stack_is_256_kib(self):
        time.sleep(0.5)
        monitor = [t for t, n in self.threads().items() if n == 'sha-monitor']
        self.assertEqual(len(monitor), 1, self.threads())
        span = stack_span(self.pid(), monitor[0])
        if span is None: self.skipTest('cannot read the stack pointer of the monitor')
        if os.environ.get('SHA_TSAN'): self.assertGreaterEqual(span, STACK_BYTES - PAGE_BYTES)
        else: self.assertTrue(STACK_BYTES - 2 * PAGE_BYTES <= span <= STACK_BYTES + 2 * PAGE_BYTES, span)

    def test_thread_set_is_stable_across_jobs(self):
        time.sleep(0.3)
        before = sorted(self.threads().values()); fds = self.fd_count()
        sid = self.build(C + 'int main(){ return 0; }')
        for k in range(1, 81): self.session.run(sid, k, '')
        self.results(80, 60)
        time.sleep(0.5)
        self.assertEqual(sorted(self.threads().values()), before)
        self.assertEqual(self.fd_count(), fds, 'descriptor leak')
        self.assertEqual(self.zombie_children(), [])

    def test_names_present(self):
        time.sleep(0.3)
        names = set(self.threads().values())
        self.assertTrue({'sha-dispatch', 'sha-monitor'} <= names, names)

    def test_shutdown_leaves_nothing(self):
        sid = self.build(C + 'int main(){ for(;;) pause(); }')
        self.session.run(sid, 1, ''); self.session.run(sid, 2, ''); time.sleep(0.5)
        self.session.p.send_signal(signal.SIGINT)
        self.assertEqual(self.session.p.wait(10), 0)
        self.assertFalse(Path(f'/proc/{self.pid()}').exists())
        self.assertEqual([l for l in leftovers() if str(self.session.root) in l[3]], [])

    def test_instant_exits_do_not_poison_the_next_watch(self):
        # The monitor can watch a pid that has already ended. No stale expiry or MLE may reach the next job.
        quick = self.build(C + 'int main(){ return 0; }')
        for k in range(1, 61): self.session.run(quick, k, '')
        got = self.results(60, 60)
        self.assertEqual({v[0][3] for v in got.values()}, {'EXIT:0'})
        f, _ = self.judge(C + 'int main(){ usleep(600000); return 0; }')
        self.assertEqual(f[3], 'EXIT:0', f)

    def test_proc_race_with_short_lived_children(self):
        # Many children start and end while the monitor walks /proc.
        src = C + ('int main(){ clock_t e = clock() + CLOCKS_PER_SEC / 2; while (clock() < e) { pid_t p = fork(); if (p == 0) _exit(0);'
                   ' int s; waitpid(p, &s, 0); } return 0; }')
        sid = self.build(src, 'c', 5000, 262144)
        self.session.run(sid, 1, ''); self.session.run(sid, 2, '')
        got = self.results(2, 30)
        for v in got.values(): self.assertEqual(v[0][3], 'EXIT:0', v[0])
        self.assertTrue(self.session.alive())

    def test_memory_over_limit_found_by_sampling(self):
        src = C + 'int main(){ char*p=malloc(200<<20); for(long i=0;i<(200<<20);i+=4096) p[i]=1; sleep(5); return 0; }'
        f, e = self.judge(src, 'c', 3000, 65536)
        self.assertEqual(f[3], 'MLE', f)
        self.assertLess(e, 3.0)

    def test_tree_memory_is_summed(self):
        src = C + ('int main(){ for(int i=0;i<4;++i) if(fork()==0){ char*p=malloc(40<<20); for(long j=0;j<(40<<20);j+=4096) p[j]=1; sleep(5); _exit(0);} sleep(5); return 0; }')
        f, e = self.judge(src, 'c', 3000, 65536)
        self.assertEqual(f[3], 'MLE', f)
        self.assertLess(e, 3.0)


if __name__ == '__main__':
    unittest.main(verbosity=2)
