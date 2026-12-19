"""Run measured CPU bursts inside one real Runner slot."""

import os
import socket
import struct
import sys
from time import monotonic_ns, process_time_ns


def work(sock):
    while packet := sock.recv(9):
        budget_ns, = struct.unpack("!Q", packet)
        if budget_ns == 0:
            return
        started_ns = monotonic_ns()
        cpu_started_ns = process_time_ns()
        cpu_ns = cpu_started_ns
        while cpu_ns - cpu_started_ns < budget_ns:
            cpu_ns = process_time_ns()
        ended_ns = monotonic_ns()
        sock.sendall(struct.pack("!QQQ", started_ns, ended_ns, cpu_ns - cpu_started_ns))


def main():
    address, slot, cpu = sys.stdin.read().split()
    os.sched_setaffinity(0, {int(cpu)})
    with socket.socket(socket.AF_UNIX, socket.SOCK_SEQPACKET) as sock:
        sock.connect(address)
        sock.sendall(struct.pack("!II", int(slot), os.getpid()))
        work(sock)


if __name__ == "__main__":
    main()
