import os
from pathlib import Path
import select
import signal
import subprocess
import sys
import tempfile
from time import monotonic, sleep


PROGRAM = '''\
import os
from pathlib import Path
import signal
import subprocess
import sys
import time

job, mode = sys.stdin.read().split()
descendant = 0
if mode == "resist":
    signal.signal(signal.SIGTERM, signal.SIG_IGN)
    script = ("import os, signal, time; os.setsid(); "
              "signal.signal(signal.SIGTERM, signal.SIG_IGN); "
              "open('descendant-ready', 'w').write(str(os.getpid())); time.sleep(30)")
    subprocess.Popen([sys.executable, "-c", script])
    while not (Path("descendant-ready").exists() and Path("descendant-ready").read_text()):
        time.sleep(0.005)
    descendant = int(Path("descendant-ready").read_text())
Path("mark.tmp").write_text(f"{os.getpid()} {descendant}")
Path("mark.tmp").rename("started")
while not Path("release").exists():
    time.sleep(0.01)
if mode == "crash":
    os.kill(os.getpid(), signal.SIGTERM)
print(job)
'''


def wait_for(predicate, error, seconds=4):
    deadline = monotonic() + seconds
    while not (result := predicate()):
        assert monotonic() < deadline, error
        sleep(0.01)
    return result


def assert_stays_true(predicate, error, seconds=0.15):
    deadline = monotonic() + seconds
    while monotonic() < deadline:
        assert predicate(), error
        sleep(0.005)


class Lines:
    def __init__(self, fd):
        self.fd = fd
        self.pending = b''

    def frame(self, seconds=4):
        deadline = monotonic() + seconds
        while b'\n' not in self.pending:
            assert select.select([self.fd], [], [], max(0, deadline - monotonic()))[0], 'no Runner frame'
            chunk = os.read(self.fd, 4096)
            assert chunk, 'Runner stream closed before the expected frame'
            self.pending += chunk
        line, self.pending = self.pending.split(b'\n', 1)
        return line.decode().split('|')

    def quiet(self):
        return not self.pending and not select.select([self.fd], [], [], 0)[0]


def exercise(binary, root, helper_failure=False):
    fifo = [root / (name + '.fifo') for name in
            ('contest_to_runner', 'checker_to_runner', 'runner_to_checker')]
    for channel in fifo:
        os.mkfifo(channel, 0o600)
    fds = [os.open(channel, os.O_RDWR | os.O_NONBLOCK) for channel in fifo]
    contest, checker, replies = fds
    reply = Lines(replies)
    tests = root / 'tests'
    tests.mkdir()
    work = {}
    runner = subprocess.Popen([binary, str(root)], stdin=subprocess.PIPE, stdout=subprocess.PIPE)
    control = Lines(runner.stdout.fileno())

    def prepare(job, mode='normal'):
        sid = f'{job:032x}'
        stage = root / 'stage' / sid
        stage.mkdir(parents=True)
        src = stage / 'job.py'
        src.write_text(PROGRAM)
        (tests / str(job)).write_text(f'{job} {mode}\n')
        os.write(contest, f'SUB|{sid}|python|{src}|20000|262144\n'.encode())
        frame = reply.frame()
        assert frame[:3] == ['COMPILED', sid, 'OK'], frame
        work[job] = Path(frame[3]).parent

    def run(*jobs):
        frames = ''.join(f'RUN|{job:032x}|1|{tests / str(job)}\n' for job in jobs).encode()
        assert os.write(checker, frames) == len(frames)

    host_pids = {}

    def host_pid_of(job, jail_pid):
        # The program sees only its own pid namespace. NSpid ends with the pid inside it. The
        # workspace of the job tells the jobs apart.
        for entry in Path("/proc").iterdir():
            if not entry.name.isdigit():
                continue
            try:
                numbers = next(l for l in (entry / "status").read_text().splitlines() if l.startswith("NSpid:")).split()[1:]
                if len(numbers) > 1 and int(numbers[-1]) == jail_pid and (entry / "cwd").resolve() == work[job]:
                    return int(entry.name)
            except (OSError, StopIteration):
                continue
        return None

    def started(job):
        marker = work[job] / 'started'
        if job in host_pids:
            return host_pids[job]
        if not marker.exists():
            return ()
        jail = tuple(map(int, marker.read_text().split()))
        mapped = tuple(host_pid_of(job, pid) if pid else 0 for pid in jail)
        if None in mapped:
            return ()  # the program is not visible yet
        host_pids[job] = mapped
        return mapped

    def release(*jobs):
        for job in jobs:
            (work[job] / 'release').touch()

    def pids(job):
        return wait_for(lambda: started(job), f'job {job} never started')

    def alive(pid):
        return Path(f'/proc/{pid}').exists()

    def result(job, frame, status='EXIT:0'):
        assert frame[:4] == ['RES', f'{job:032x}', '1', status], frame
        assert not alive(started(job)[0]), f'job {job} exited before it was reaped'
        if status == 'EXIT:0':
            assert Path(frame[6]).parent == work[job], frame
            assert Path(frame[6]).read_text() == f'{job}\n', frame

    def cancel(job):
        runner.stdin.write(f'CANCEL|{job:032x}|{"f" * 32}\n'.encode())
        runner.stdin.flush()

    try:
        if helper_failure:
            prepare(1, 'resist')
            prepare(2)
            prepare(3)
            run(1, 2, 3)
            leader, descendant = pids(1)
            survivor, _ = pids(2)
            assert descendant and all(alive(pid) for pid in (leader, descendant, survivor))
            assert not started(3), 'third job started while both slots were occupied'
            # SIGKILL the helper, while leaving both judged programs and the escaped child live.
            def parent(pid):
                return int(Path(f'/proc/{pid}/stat').read_text().rsplit(')', 1)[1].split()[1])
            init = parent(leader)  # PID 1 of the jail
            owner = parent(init)
            assert owner > 1 and owner != runner.pid, 'judged program has no private execution helper'
            owner_fd = os.pidfd_open(owner)
            judged_fds = [os.pidfd_open(pid) for pid in (leader, descendant, survivor)]
            try:
                signal.pidfd_send_signal(owner_fd, signal.SIGKILL)
                assert runner.wait(timeout=4) > 0, 'helper failure did not stop Runner with an error'
                assert not started(3), 'Runner dispatched the queued job after helper failure'
                assert not any(alive(pid) for pid in (owner, leader, descendant, survivor)), 'helper failure leaked a process'
            finally:
                os.close(owner_fd)
                for fd in judged_fds:
                    try:
                        signal.pidfd_send_signal(fd, signal.SIGKILL)
                    except ProcessLookupError:
                        pass
                    os.close(fd)
            print('M5: execution-helper failure stopped admission and reaped both active trees, including an escaped descendant.')
            return

        for job in range(1, 11):
            prepare(job, 'crash' if job == 1 else 'normal')
        run(*range(1, 11))
        for first in range(1, 11, 2):
            pair = {first, first + 1}
            children = {job: pids(job)[0] for job in pair}
            assert_stays_true(lambda: all(alive(pid) for pid in children.values()) and
                              not any(started(job) for job in range(first + 2, 11)),
                              f'more than two jobs started or a held job left: {pair}')
            release(*pair)
            for _ in pair.copy():
                frame = reply.frame()
                job = int(frame[1], 16)
                assert job in pair, frame
                pair.remove(job)
                result(job, frame, f'SIG:{signal.SIGTERM}' if job == 1 else 'EXIT:0')
        print('M5: 10 FIFO jobs finished in five overlapping pairs. Third job waited on all five pairs.')

        prepare(11, 'resist')
        for job in range(12, 16):
            prepare(job)
        run(11, 12, 13, 14, 15)
        leader, descendant = pids(11)
        survivor, _ = pids(12)
        assert descendant and alive(descendant) and alive(survivor)
        cancel(13)
        assert control.frame() == ['CLEANUP', f'{13:032x}', '0', 'CLEANED', '0', '0']
        cancel(11)
        assert control.frame() == ['CLEANUP', f'{11:032x}', '1', 'TERMINATING', '0', '0']
        assert_stays_true(lambda: alive(leader) and alive(survivor) and not started(14),
                          'slot was reused before TERM grace or another job was killed')
        cleaned = control.frame()
        assert cleaned[:4] == ['CLEANUP', f'{11:032x}', '1', 'CLEANED'] and cleaned[5] == '0', cleaned
        assert int(cleaned[4]) >= 2 and not alive(leader) and not alive(descendant), cleaned
        replacement, _ = pids(14)
        assert alive(replacement) and alive(survivor) and not started(13) and not started(15)
        release(12)
        result(12, reply.frame())
        queued, _ = pids(15)
        assert alive(replacement) and alive(queued) and not started(13)
        runner.send_signal(signal.SIGINT)
        assert runner.wait(timeout=4) == 0, 'Runner did not stop cleanly after two active jobs'
        assert not alive(replacement) and not alive(queued) and reply.quiet()
        assert all(channel.exists() for channel in fifo), 'session FIFOs were removed by Runner'
        print('M5: cancel retained the slot through descendant cleanup, spared the other slot, and reclaimed capacity. SIGINT reaped two active jobs.')
    finally:
        if runner.poll() is None:
            release(*work)
            runner.send_signal(signal.SIGINT)
            try:
                runner.wait(timeout=4)
            except subprocess.TimeoutExpired:
                runner.kill()
                runner.wait(timeout=4)
        runner.stdin.close()
        runner.stdout.close()
        for fd in fds:
            os.close(fd)


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='sharunner-slots-') as temporary:
        exercise(sys.argv[1], Path(temporary))
    with tempfile.TemporaryDirectory(prefix='sharunner-slot-failure-') as temporary:
        exercise(sys.argv[1], Path(temporary), helper_failure=True)
