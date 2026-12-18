"""Connect two CPU workers through the built Runner's real FIFO service."""

from contextlib import ExitStack
import os
from pathlib import Path
import select
import signal
import socket
import struct
import subprocess
import tempfile
from time import monotonic


_STARTUP_S = 10
_STOP_S = 5
_IDS = ("0" * 31 + "1", "0" * 31 + "2")


def run_slice(sock, cpu_ns):
    if cpu_ns <= 0:
        raise ValueError("CPU slice must be positive")
    sock.sendall(struct.pack("!Q", cpu_ns))


def read_slice(sock):
    packet = sock.recv(25)
    if len(packet) != 24:
        raise RuntimeError("Runner worker closed or returned an invalid slice")
    return struct.unpack("!QQQ", packet)


class _Frames:
    def __init__(self, fd):
        self.fd = fd
        self.pending = b""

    def read(self, deadline):
        while b"\n" not in self.pending:
            if not select.select([self.fd], [], [], max(0, deadline - monotonic()))[0]:
                raise RuntimeError("Timed out waiting for a Runner FIFO reply")
            self.pending += os.read(self.fd, 4096)
        line, self.pending = self.pending.split(b"\n", 1)
        fields = line.decode().split("|")
        if fields[0] == "LIMIT":
            raise RuntimeError(f"Runner stopped an experiment worker: {line.decode()}")
        return fields


def _write(fd, frame):
    message = frame.encode()
    if os.write(fd, message) != len(message):
        raise RuntimeError("Runner FIFO accepted a partial frame")


class RunnerSession:
    """Keep both Runner slots occupied by independent, CPU-pinned workers."""

    def __init__(self, binary: Path, cpus: tuple[int, int], timeout_s: int):
        if len(cpus) != 2 or len(set(cpus)) != 2 or not set(cpus) <= os.sched_getaffinity(0):
            raise ValueError("Select two distinct CPUs available to this process")
        if not 0 < timeout_s <= 2_147_483:
            raise ValueError("Runner timeout is out of range")
        self.binary = Path(binary).resolve(strict=True)
        self.cpus = cpus
        self.timeout_s = timeout_s
        self.sockets = []
        self.worker_pids = []
        self._stack = ExitStack()
        self._runner = None

    def __enter__(self):
        try:
            self._start()
        except BaseException:
            self._close()
            raise
        return self

    def _start(self):
        root = Path(self._stack.enter_context(tempfile.TemporaryDirectory(prefix="sha-exp01-", dir="/tmp")))
        listener = self._stack.enter_context(socket.socket(socket.AF_UNIX, socket.SOCK_SEQPACKET))
        address = str(root / "slots.sock")
        listener.bind(address)
        listener.listen(2)

        fds = []
        for name in ("contest_to_runner", "checker_to_runner", "runner_to_checker"):
            path = root / f"{name}.fifo"
            os.mkfifo(path, 0o600)
            fd = os.open(path, os.O_RDWR | os.O_NONBLOCK)
            self._stack.callback(os.close, fd)
            fds.append(fd)
        contest, checker, replies = fds
        self._frames = _Frames(replies)
        self._runner = subprocess.Popen([self.binary, root], stdin=subprocess.DEVNULL)

        tests = root / "tests"
        tests.mkdir()
        fixture = Path(__file__).with_name("slot_worker.py").read_bytes()
        for slot, sid in enumerate(_IDS):
            stage = root / "stage" / sid
            stage.mkdir(parents=True)
            source = stage / "slot_worker.py"
            source.write_bytes(fixture)
            (tests / str(slot)).write_text(f"{address} {slot} {self.cpus[slot]}\n")
            _write(contest, f"SUB|{sid}|python|{source}|{self.timeout_s * 1000}|262144\n")
            frame = self._frames.read(monotonic() + _STARTUP_S)
            if frame[:3] != ["COMPILED", sid, "OK"]:
                raise RuntimeError(f"Runner compile failed: {frame}")

        _write(checker, "".join(f"RUN|{sid}|1|{tests / str(slot)}\n" for slot, sid in enumerate(_IDS)))
        connected = {}
        for _ in _IDS:
            listener.settimeout(_STARTUP_S)
            client, _ = listener.accept()
            self._stack.enter_context(client)
            client.settimeout(_STARTUP_S)
            packet = client.recv(9)
            if len(packet) != 8:
                raise RuntimeError("Runner worker returned an invalid identity")
            slot, pid = struct.unpack("!II", packet)
            peer_pid, uid, _ = struct.unpack("3i", client.getsockopt(socket.SOL_SOCKET, socket.SO_PEERCRED, 12))
            if slot not in (0, 1) or slot in connected or pid != peer_pid or uid != os.getuid():
                raise RuntimeError(f"Unexpected Runner worker identity: slot {slot}, PID {pid}")
            if os.sched_getaffinity(pid) != {self.cpus[slot]}:
                raise RuntimeError(f"Runner worker {pid} has the wrong CPU affinity")
            connected[slot] = client, pid
        self.sockets, self.worker_pids = ([connected[slot][index] for slot in range(2)] for index in range(2))

    def _finish(self):
        for sock in self.sockets:
            sock.sendall(struct.pack("!Q", 0))
        expected = set(_IDS)
        deadline = monotonic() + _STOP_S
        while expected:
            frame = self._frames.read(deadline)
            if len(frame) != 7 or frame[0] != "RES" or frame[1] not in expected or frame[2:4] != ["1", "EXIT:0"]:
                raise RuntimeError(f"Unexpected Runner worker result: {frame}")
            expected.remove(frame[1])

    def _close(self):
        try:
            if self._runner is not None and self._runner.poll() is None:
                self._runner.send_signal(signal.SIGINT)
                try:
                    self._runner.wait(timeout=_STOP_S)
                except subprocess.TimeoutExpired:
                    self._runner.kill()
                    self._runner.wait(timeout=_STOP_S)
        finally:
            self._stack.close()

    def __exit__(self, exc_type, exc, traceback):
        try:
            if exc_type is None:
                self._finish()
        finally:
            self._close()
        if exc_type is None and self._runner.returncode != 0:
            raise RuntimeError(f"Runner did not exit cleanly: {self._runner.returncode}")
