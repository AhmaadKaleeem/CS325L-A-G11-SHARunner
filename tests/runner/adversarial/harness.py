"""Harness for adversarial Runner tests.

A Session starts one Runner on private FIFOs. Tests send hostile input and
check that the Runner stays alive, answers each request and leaves no process.
The Runner path comes from the RUNNER environment variable.
"""
import os, select, subprocess, tempfile, time, signal, random
from pathlib import Path
BIN = os.environ.get('RUNNER', 'sharunner-runner')

class Lines:
    def __init__(self, fd): self.fd, self.pending = fd, b''
    def frame(self, seconds=5):
        dl = time.monotonic() + seconds
        while b'\n' not in self.pending:
            r = select.select([self.fd], [], [], max(0, dl - time.monotonic()))[0]
            if not r: return None
            c = os.read(self.fd, 65536)
            if not c: return 'EOF'
            self.pending += c
        line, self.pending = self.pending.split(b'\n', 1)
        return line.decode(errors='replace').split('|')
    def all(self, seconds=0.5):
        out = []
        while True:
            f = self.frame(seconds)
            if f is None or f == 'EOF': return out
            out.append(f)

class Session:
    def __init__(self, stdin_pipe=True, bin=BIN):
        self.root = Path(tempfile.mkdtemp(prefix='shafz', dir='/tmp'))
        os.chmod(self.root, 0o700)
        self.fifo = [self.root / (n + '.fifo') for n in ('contest_to_runner', 'checker_to_runner', 'runner_to_checker')]
        for f in self.fifo: os.mkfifo(f, 0o600)
        self.fds = [os.open(f, os.O_RDWR | os.O_NONBLOCK) for f in self.fifo]
        self.contest, self.checker, self.replies = self.fds
        self.reply = Lines(self.replies)
        (self.root / 'tests').mkdir()
        self.p = subprocess.Popen([bin, str(self.root)], stdin=subprocess.PIPE if stdin_pipe else subprocess.DEVNULL,
                                  stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        self.ctl = Lines(self.p.stdout.fileno())
        self.n = 0
    def sid(self, k=None):
        if k is None: self.n += 1; k = self.n
        return f'{k:032x}'
    def stage(self, sid, src, name='a'):
        d = self.root / 'stage' / sid; d.mkdir(parents=True, exist_ok=True)
        p = d / name; p.write_text(src) if isinstance(src, str) else p.write_bytes(src)
        return p
    def sub(self, sid, lang, path, tl=1000, ml=262144):
        self.wc(f'SUB|{sid}|{lang}|{path}|{tl}|{ml}\n')
    def wc(self, s): self.w(self.contest, s)
    def wk(self, s): self.w(self.checker, s)
    def w(self, fd, s):
        b = s.encode() if isinstance(s, str) else s
        while b:
            try: n = os.write(fd, b); b = b[n:]
            except BlockingIOError: time.sleep(0.001)
    def control(self, s):
        self.p.stdin.write(s.encode()); self.p.stdin.flush()
    def test(self, name, data):
        p = self.root / 'tests' / name
        p.write_text(data) if isinstance(data, str) else p.write_bytes(data)
        return p
    def compile(self, src, lang='cpp', tl=1000, ml=262144, timeout=30):
        sid = self.sid(); p = self.stage(sid, src); self.sub(sid, lang, p, tl, ml)
        f = self.reply.frame(timeout)
        return sid, f
    def run(self, sid, k, inp, timeout=10):
        t = self.test(f'{sid}-{k}', inp)
        self.wk(f'RUN|{sid}|{k}|{t}\n')
    def alive(self): return self.p.poll() is None
    def stop(self, sig=signal.SIGINT, t=10):
        if self.p.poll() is None:
            self.p.send_signal(sig)
            try: self.p.wait(t)
            except subprocess.TimeoutExpired: self.p.kill(); self.p.wait(); return 'HUNG'
        return self.p.returncode

def children_of(pid):
    out = []
    for d in Path('/proc').iterdir():
        if not d.name.isdigit(): continue
        try:
            st = (d / 'stat').read_text(); f = st.rsplit(')', 1)[1].split()
            out.append((int(d.name), int(f[1]), int(f[2]), f[0], st.split('(')[1].rsplit(')')[0]))
        except Exception: pass
    return out

def leftovers(root=None):
    """Processes of this user that look like judged programs or helpers."""
    res = []
    for d in Path('/proc').iterdir():
        if not d.name.isdigit(): continue
        try:
            cmd = (d / 'cmdline').read_bytes().replace(b'\0', b' ').decode(errors='replace')
            st = (d / 'stat').read_text().rsplit(')', 1)[1].split()
        except Exception: continue
        if ('/tmp/shafz' in cmd or '--execution-host' in cmd or 'shafz' in cmd) or st[0] == 'Z':
            res.append((d.name, st[0], st[1], cmd[:120]))
    return res
