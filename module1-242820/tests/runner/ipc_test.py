import os
from pathlib import Path
import select
import signal
import subprocess
import sys
import tempfile
from time import monotonic


def block_dispatch_signals():
    signal.pthread_sigmask(signal.SIG_BLOCK, {signal.SIGCHLD, signal.SIGINT})


def child_pids(runner_pid):
    tasks = Path(f'/proc/{runner_pid}/task')
    return {pid for task in tasks.iterdir() for pid in (task / 'children').read_text().split()}


def descendants(pid):
    found = set()
    for child in child_pids(pid):
        found.add(int(child))
        found |= descendants(int(child))
    return found


def host_pid_of(runner_pid, jail_pid):
    # NSpid lists the pid in each namespace, the outer one first. The last number is the jail pid.
    for pid in descendants(runner_pid):
        try:
            line = next(l for l in Path(f'/proc/{pid}/status').read_text().splitlines() if l.startswith('NSpid:'))
        except (OSError, StopIteration):
            continue
        numbers = line.split()[1:]
        if len(numbers) > 1 and int(numbers[-1]) == jail_pid:
            return pid
    raise AssertionError(f'no host process for jail pid {jail_pid}')


def host_pid():
    # A judged program sees only its own pid namespace. The test maps the pid to the host pid.
    return 'str(os.getpid())'


def events(runner, count):
    lines = []
    deadline = monotonic() + 3
    while len(lines) < count:
        assert select.select([runner.stdout], [], [], max(0, deadline - monotonic()))[0], 'no GUI event'
        lines.extend(os.read(runner.stdout.fileno(), 4096).decode().splitlines())
    return [line.split('|') for line in lines]


def check_cancel(contest, checker, receive, replies, runner, root, tests, input_file):
    """CANCEL on stdin: a running test is killed with its descendants. No RES follows."""
    cancel_id, request = 'e' * 32, 'f' * 32
    source = root / 'stage' / cancel_id / 'hold.py'
    source.parent.mkdir()
    source.write_text('import os, signal, subprocess, sys, time\n'
                      'signal.signal(signal.SIGTERM, signal.SIG_IGN)\n'
                      'child = subprocess.Popen([sys.executable, "-c", "import os, signal, time\\n"\n'
                      '    "os.setsid()\\nsignal.signal(signal.SIGTERM, signal.SIG_IGN)\\n"\n'
                      f'    "open(\'started\', \'w\').write({host_pid()})\\ntime.sleep(30)"])\n'
                      'time.sleep(30)\n')
    os.write(contest, f'SUB|{cancel_id}|python|{source}|20000|262144\n'.encode())
    frame = receive()
    assert frame[:3] == ['COMPILED', cancel_id, 'OK'], frame
    workspace = Path(frame[3]).parent
    os.write(checker, f'RUN|{cancel_id}|1|{input_file}\n'.encode())
    deadline = monotonic() + 3
    while not (workspace / 'started').exists() or not (workspace / 'started').read_text():
        assert monotonic() < deadline, 'Cancel test program did not start'
        select.select([], [], [], 0.01)
    escaped = host_pid_of(runner.pid, int((workspace / 'started').read_text()))
    started = monotonic()
    runner.stdin.write(f'CANCEL|{cancel_id}|{request}\nCANCEL|{cancel_id}|{request}\n'.encode())
    runner.stdin.flush()
    phase = events(runner, 2)
    elapsed_ms = (monotonic() - started) * 1000
    assert phase[0] == ['CLEANUP', cancel_id, '1', 'TERMINATING', '0', '0'], phase
    assert phase[1][:4] == ['CLEANUP', cancel_id, '1', 'CLEANED'] and phase[1][5] == '0', phase
    assert int(phase[1][4]) >= 2, phase  # the program and the session escapee
    assert not Path(f'/proc/{escaped}').exists() or (
        Path(f'/proc/{escaped}/stat').read_text().rsplit(')', 1)[1].split()[0] == 'Z')
    assert not child_pids(runner.pid), 'Cancel left a child process'
    assert not select.select([replies], [], [], 0.3)[0], 'A cancelled run must not produce RES'
    assert not select.select([runner.stdout], [], [], 0.1)[0], 'Repeated cancel must be silent'
    # Queued work of a cancelled submission is dropped. An unknown ID gets an ack.
    os.write(checker, f'RUN|{cancel_id}|2|{input_file}\n'.encode())
    runner.stdin.write(f'CANCEL|{"9" * 32}|{request}\n'.encode())
    runner.stdin.flush()
    assert events(runner, 1) == [['CANCEL_ACK', '9' * 32, request, 'UNKNOWN']]
    assert not select.select([replies], [], [], 0.2)[0]
    print(f'G1: cancel killed a TERM-resistant group and a setsid descendant in {elapsed_ms:.1f} ms')


def run_case(binary, root):
    names = ('contest_to_runner', 'checker_to_runner', 'runner_to_checker')
    fifo = [root / (name + '.fifo') for name in names]
    for path in fifo:
        os.mkfifo(path, 0o600)
    submission = 'a' * 32
    stage = root / 'stage' / submission
    stage.mkdir(parents=True)
    source = stage / 'source.py'
    source.write_text('import sys\n'
                      'sys.stdout.buffer.write(b"o" * (512 * 1024))\n'
                      'data = sys.stdin.buffer.read()\n'
                      'sys.stdout.buffer.write(b"x" * (8 * 1024 * 1024) if data == b"cap" else data)\n')
    (stage / 'link').symlink_to(source)
    tests = root / 'tests'
    tests.mkdir()
    input_file = tests / 'input'
    input_file.write_bytes(b'i' * (512 * 1024))
    (tests / 'cap').write_bytes(b'cap')
    (tests / 'link').symlink_to(source)

    contest, checker, replies = [os.open(p, os.O_RDWR | os.O_NONBLOCK) for p in fifo]
    pending = b''

    def receive():
        nonlocal pending
        while b'\n' not in pending:
            # A sleeping program gets TLE after 3 s: 2 * 1000 ms + 1000 ms.
            assert select.select([replies], [], [], 6)[0], 'Runner reply timed out'
            pending += os.read(replies, 4096)
        line, pending = pending.split(b'\n', 1)
        return line.decode().split('|')

    try:
        session = '1' * 32
        with subprocess.Popen([binary, str(root), session], preexec_fn=block_dispatch_signals,
                          stdin=subprocess.PIPE, stdout=subprocess.PIPE) as runner:
            try:
                assert events(runner, 1) == [['READY', session]]
                sub = f'SUB|{submission}|python|{source}|5000|262144\n'.encode()
                overlong = sub.replace(b'|5000|', b'|' + b'0' * 4096 + b'5000|')
                forbidden = sub.replace(os.fsencode(source), os.fsencode(stage / 'link'))
                os.write(contest, overlong[:4096])
                os.write(contest, overlong[4096:] + forbidden + b'SUB|broken\r\nSUB|bad\x00line\n' + sub[:44])
                assert not select.select([replies], [], [], 0.1)[0]
                # Fill the reply FIFO and force a whole-frame retry.
                filler = b'F' * os.fpathconf(replies, 'PC_PIPE_BUF')
                filled = 0
                try:
                    while True:
                        filled += os.write(replies, filler)
                except BlockingIOError:
                    pass
                os.write(contest, sub[44:] + sub)
                artifact = root / 'run' / submission / 'main.py'
                for _ in range(200):
                    if (artifact.parent / '__pycache__').exists():
                        break
                    select.select([], [], [], 0.01)
                else:
                    raise AssertionError('Runner did not prepare submission under backpressure')
                select.select([], [], [], 0.1)
                while filled:
                    chunk = os.read(replies, min(filled, 4096))
                    assert chunk == b'F' * len(chunk)
                    filled -= len(chunk)
                assert receive() == ['COMPILED', submission, 'OK', str(artifact)]

                def run(test, path):
                    return f'RUN|{submission}|{test}|{path}\n'.encode()

                os.write(checker, sub + run(5, tests / '..' / 'unpublished') +
                         run(1, input_file) + run(1, input_file) + run(2, tests / 'link') +
                         run(3, input_file) + run(4, tests / 'cap'))
                assert receive() == ['RES', submission, '5', 'IE', '0', '0', '-']  # path outside tests/
                for test in ('1', '2', '3', '4'):
                    message = receive()
                    assert message[:3] == ['RES', submission, test], message
                    assert all(field.isdecimal() for field in message[4:6]), message
                    if test in ('2', '4'):
                        assert message[3:] == ['IE', '0', '0', '-'], message
                    else:
                        assert message[3] == 'EXIT:0', message
                        output = Path(message[6])
                        assert output.parent == artifact.parent, message
                        assert output.read_bytes() == b'o' * (512 * 1024) + input_file.read_bytes()
                assert len(list(artifact.parent.glob('output-*'))) == 2

                invalid_id = 'b' * 32
                broken = root / 'stage' / invalid_id / 'broken.py'
                broken.parent.mkdir()
                broken.write_text('def (:\n')
                os.write(contest, f'SUB|{invalid_id}|python|{broken}|5000|262144\n'.encode())
                assert receive() == ['COMPILED', invalid_id, 'CE', '-']

                loop_id = 'c' * 32
                loop = root / 'stage' / loop_id / 'loop.cpp'
                loop.parent.mkdir()
                loop.write_text('int main() { volatile unsigned n = 0; for (;;) ++n; }\n')
                os.write(contest, f'SUB|{loop_id}|cpp|{loop}|1000|65536\n'.encode())
                assert receive()[:3] == ['COMPILED', loop_id, 'OK']
                started = monotonic()
                os.write(checker, f'RUN|{loop_id}|1|{input_file}\n'.encode())
                assert receive() == ['LIMIT', loop_id, '1', 'TLE'], 'LIMIT must precede RES'
                reply = receive()
                elapsed_ms = (monotonic() - started) * 1000
                assert reply[:4] == ['RES', loop_id, '1', 'TLE'], reply
                assert not child_pids(runner.pid), 'AT-02 left a child process'
                print(f'AT-02: TLE after {elapsed_ms:.1f} ms wall, {reply[4]} ms CPU, child reaped')
                assert 1000 <= elapsed_ms <= 1200, f'AT-02 outside 1,000–1,200 ms: {elapsed_ms:.1f} ms'
                assert not pending and not select.select([replies], [], [], 0.1)[0]

                stop_id = 'd' * 32
                sleeper = root / 'stage' / stop_id / 'sleeper.py'
                sleeper.parent.mkdir()
                sleeper.write_text('import os, signal, sys, time\n'
                                   'if sys.stdin.buffer.read(1):\n'
                                   '    signal.signal(signal.SIGTERM, signal.SIG_IGN)\n'
                                   f'with open("started", "w") as f: f.write({host_pid()})\n'
                                   'time.sleep(10)\n')
                os.write(contest, f'SUB|{stop_id}|python|{sleeper}|1000|65536\n'.encode())
                frame = receive()
                assert frame[:3] == ['COMPILED', stop_id, 'OK'], frame
                workspace = Path(frame[3]).parent
                empty_input = tests / 'empty'
                empty_input.touch()
                sleeping_since = monotonic()
                os.write(checker, f'RUN|{stop_id}|1|{empty_input}\n'.encode())
                assert receive() == ['LIMIT', stop_id, '1', 'TLE'], 'LIMIT must precede RES'
                reply = receive()
                sleep_elapsed_ms = (monotonic() - sleeping_since) * 1000
                assert reply[:4] == ['RES', stop_id, '1', 'TLE'], reply
                assert 2800 <= sleep_elapsed_ms <= 3300, sleep_elapsed_ms  # wall limit: 2 * 1000 + 1000 ms
                assert int(reply[4]) < 500, 'Sleeping case must exercise the wall limit'
                assert not child_pids(runner.pid), 'Sleeping test left a child process'
                print(f'M4: sleeping child hit the elapsed limit at {sleep_elapsed_ms:.1f} ms, {reply[4]} ms CPU')

                check_cancel(contest, checker, receive, replies, runner, root, tests, input_file)

                started = workspace / 'started'
                started.unlink()
                os.write(checker, f'RUN|{stop_id}|2|{input_file}\nRUN|{stop_id}|3|{input_file}\n'.encode())
                deadline = monotonic() + 3
                while not started.exists() or not started.read_text():
                    assert monotonic() < deadline, 'Shutdown test child did not start'
                    select.select([], [], [], 0.01)
                child_pid = host_pid_of(runner.pid, int(started.read_text()))
                with_pid = os.pidfd_open(child_pid)
                try:
                    tasks = Path(f'/proc/{runner.pid}/task')
                    threads = {(task / 'comm').read_text().strip() for task in tasks.iterdir()}
                    assert {'sha-dispatch', 'sha-monitor'} <= threads, threads
                    assert child_pid in descendants(runner.pid), child_pid
                    shutdown_started = monotonic()
                    runner.send_signal(signal.SIGINT)
                    assert runner.wait(timeout=2) == 0, 'Runner did not shut down cleanly'
                    assert not Path(f'/proc/{child_pid}').exists(), 'Runner left a live child or zombie'
                    assert not (workspace / 'output-3').exists(), 'Runner dispatched queued work'
                    assert not select.select([replies], [], [], 0)[0], 'Runner emitted a result on shutdown'
                    assert all(path.exists() for path in fifo), 'Runner removed session FIFOs'
                    assert runner.stdout.read().decode().splitlines() == [f'STOPPED|{session}']
                    shutdown_ms = (monotonic() - shutdown_started) * 1000
                    print(f'M3: SIGINT reaped the active child and stopped Runner in {shutdown_ms:.1f} ms')
                finally:
                    try:
                        signal.pidfd_send_signal(with_pid, signal.SIGKILL)
                    except ProcessLookupError:
                        pass
                    os.close(with_pid)
            finally:
                runner.terminate()
                runner.wait(timeout=3)
    finally:
        for fd in (contest, checker, replies):
            os.close(fd)


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='sharunner-ipc-') as directory:
        run_case(sys.argv[1], Path(directory))
