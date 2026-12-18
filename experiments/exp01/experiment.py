"""Measure two-slot FCFS and Round Robin using real WSL Runner workers."""

import argparse
import csv
import hashlib
import json
import os
import platform
import random
import select
import subprocess
from collections import deque
from dataclasses import dataclass
from datetime import datetime, timezone
from pathlib import Path
from statistics import mean
from time import monotonic_ns

from runner_session import RunnerSession, read_slice, run_slice


NS_PER_MS = 1_000_000
POLICIES = (('FCFS', None), ('RR', 10), ('RR', 50), ('RR', 100))
CPU_DEMAND_MS = (25, 130)
WORKER_TIMEOUT_S = 900


@dataclass
class Job:
    number: int
    remaining_ns: int
    ready_ns: int = 0
    wait_ns: int = 0
    first_ns: int = 0
    service_ns: int = 0
    slices: int = 0


def run_trial(sockets, demands, quantum_ms, trace):
    pending = deque(Job(number, demand * NS_PER_MS) for number, demand in enumerate(demands, 1))
    active = {}
    completed = []
    dispatch_count = 0
    origin = monotonic_ns()
    boundaries = []

    while pending or active:
        for slot, connection in enumerate(sockets):
            if not pending or connection in active:
                continue
            job = pending.popleft()
            budget = job.remaining_ns
            if quantum_ms is not None:
                budget = min(budget, quantum_ms * NS_PER_MS)
            dispatch_count += 1
            assigned = monotonic_ns() - origin
            run_slice(connection, budget)
            active[connection] = (slot, job, budget, dispatch_count, assigned)

        readable, _, _ = select.select(list(active), [], [], 10)
        if not readable:
            raise TimeoutError('No Runner slot returned a CPU slice in 10 seconds')
        finished = [(read_slice(connection), active.pop(connection)) for connection in readable]
        finished.sort(key=lambda item: (item[0][1], item[1][0]))
        for (start, finish, cpu), (slot, job, budget, dispatch, assigned) in finished:
            started_ns = start - origin
            finished_ns = finish - origin
            observed_ns = monotonic_ns() - origin
            if not job.ready_ns <= assigned <= started_ns < finished_ns <= observed_ns:
                raise ValueError(f'Invalid Runner timing for job {job.number}')
            if cpu < budget:
                raise ValueError(f'Job {job.number} ended its slice before its CPU budget')
            trace.writerow([dispatch, slot, job.number, budget, job.ready_ns, assigned,
                            started_ns, finished_ns, observed_ns, cpu])
            boundaries.extend(((started_ns, 1), (finished_ns, -1)))
            job.wait_ns += started_ns - job.ready_ns
            job.service_ns += finished_ns - started_ns
            if job.slices == 0:
                job.first_ns = started_ns
            job.slices += 1
            job.remaining_ns -= budget
            if job.remaining_ns:
                job.ready_ns = finished_ns
                pending.append(job)
            else:
                completed.append([job.number, job.wait_ns / NS_PER_MS, finished_ns / NS_PER_MS,
                                  job.first_ns / NS_PER_MS, job.service_ns / NS_PER_MS, job.slices])

    concurrent = peak = 0
    for _, delta in sorted(boundaries):
        concurrent += delta
        peak = max(concurrent, peak)
    if peak != 2:
        raise ValueError(f'Expected two overlapping CPU slices, observed peak {peak}')
    return sorted(completed), peak, dispatch_count


class PrefixedWriter:
    def __init__(self, writer, prefix):
        self.writer = writer
        self.prefix = prefix

    def writerow(self, row):
        self.writer.writerow([*self.prefix, *row])


def csv_header(file, columns):
    writer = csv.writer(file)
    writer.writerow(columns.split(','))
    return writer


def file_sha256(path):
    with path.open('rb') as file:
        return hashlib.file_digest(file, 'sha256').hexdigest()


def git_revision(root):
    return subprocess.check_output(['git', 'rev-parse', 'HEAD'], cwd=root, text=True).strip()


def cpu_topology(cpu):
    root = Path(f'/sys/devices/system/cpu/cpu{cpu}/topology')
    return [(root / name).read_text().strip() for name in ('physical_package_id', 'core_id')]


def read_environment(args):
    repo = Path(__file__).resolve().parents[2]
    cpuinfo = Path('/proc/cpuinfo').read_text().splitlines()
    model = next((line.split(':', 1)[1].strip() for line in cpuinfo if line.startswith('model name')), '')
    quota_files = [Path('/sys/fs/cgroup/cpu.max'), Path('/sys/fs/cgroup/cpu/cpu.cfs_quota_us')]
    return {
        'status': 'running', 'started_utc': datetime.now(timezone.utc).isoformat(),
        'kernel': platform.release(), 'machine': platform.machine(), 'python': platform.python_version(),
        'cpu_model': model, 'allowed_cpus': sorted(os.sched_getaffinity(0)), 'worker_cpus': args.cpus,
        'worker_core_ids': [cpu_topology(cpu) for cpu in args.cpus],
        'cpu_quota': {str(path): path.read_text().strip() for path in quota_files if path.is_file()},
        'git_head': git_revision(repo),
        'git_status': subprocess.check_output(['git', 'status', '--short'], cwd=repo, text=True).splitlines(),
        'runner_binary_sha256': file_sha256(args.runner),
        'harness_sha256': {path.name: file_sha256(path) for path in sorted(Path(__file__).parent.glob('*.py'))},
        'job_counts': args.sizes, 'seeds': args.seeds, 'cpu_demand_ms': CPU_DEMAND_MS,
        'policies': POLICIES, 'slots': 2, 'arrivals': 'one batch at 0 ms',
        'quantum_clock': 'worker process CPU time', 'metrics_clock': 'shared Linux monotonic time',
        'worker_timeout_s': WORKER_TIMEOUT_S,
    }


def measure(args):
    metadata = read_environment(args)
    args.output.mkdir(parents=True, exist_ok=False)
    manifest_path = args.output / 'environment.json'

    def save_metadata():
        manifest_path.write_text(json.dumps(metadata, indent=2) + '\n', encoding='utf-8')

    save_metadata()
    try:
        with (args.output / 'workload.csv').open('w', newline='') as workload_file, \
             (args.output / 'slices.csv').open('w', newline='') as slice_file, \
             (args.output / 'job_metrics.csv').open('w', newline='') as job_file, \
             (args.output / 'trial_metrics.csv').open('w', newline='') as trial_file, \
             RunnerSession(args.runner, tuple(args.cpus), WORKER_TIMEOUT_S) as session:
            workload_out = csv_header(workload_file, 'jobs,seed,job,arrival_ms,demand_cpu_ms')
            prefix = 'jobs,seed,policy,quantum_ms,'
            slices_out = csv_header(slice_file, prefix + 'dispatch_index,slot,job,assigned_cpu_ns,ready_ns,'
                                   'assigned_ns,started_ns,finished_ns,observed_ns,used_cpu_ns')
            jobs_out = csv_header(job_file, prefix + 'job,wait_ms,turnaround_ms,first_dispatch_ms,service_wall_ms,slices')
            trial_out = csv_header(trial_file, prefix + 'mean_wait_ms,mean_turnaround_ms,mean_first_dispatch_ms,peak_slots,slices')
            metadata['runner_worker_pids'] = session.worker_pids
            metadata['trial_order'] = []
            save_metadata()
            for jobs in args.sizes:
                for seed in args.seeds:
                    rng = random.Random(seed)
                    demands = [rng.randint(*CPU_DEMAND_MS) for _ in range(jobs)]
                    workload_out.writerows((jobs, seed, n, 0, demand) for n, demand in enumerate(demands, 1))
                    order = list(POLICIES)
                    random.Random((jobs << 32) + seed).shuffle(order)
                    for policy, quantum in order:
                        trial = (jobs, seed, policy, quantum)
                        metadata['trial_order'].append(trial)
                        rows, peak, slices = run_trial(session.sockets, demands, quantum, PrefixedWriter(slices_out, trial))
                        jobs_out.writerows([*trial, *row] for row in rows)
                        wait, turnaround, first = (mean(row[i] for row in rows) for i in (1, 2, 3))
                        trial_out.writerow([*trial, wait, turnaround, first, peak, slices])
                        for file in (workload_file, slice_file, job_file, trial_file):
                            file.flush()
                        print(f'{jobs:3d} jobs, seed {seed:2d}, {policy} {quantum or "-":>3}: '
                              f'wait {wait:8.2f} ms, turnaround {turnaround:8.2f} ms, peak {peak}', flush=True)
        metadata['status'] = 'measured'
        metadata['worker_exit'] = 'two EXIT:0 results and clean Runner shutdown'
    except BaseException as exc:
        metadata['status'] = 'failed'
        metadata['error'] = repr(exc)
        raise
    finally:
        metadata['finished_utc'] = datetime.now(timezone.utc).isoformat()
        save_metadata()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--runner', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--sizes', type=int, nargs='+', default=[10, 25, 50, 100, 200])
    parser.add_argument('--seeds', type=int, nargs='+', default=[11, 29, 47])
    parser.add_argument('--cpus', type=int, nargs=2, default=[0, 2])
    args = parser.parse_args()
    args.runner = args.runner.resolve()
    if not args.runner.is_file() or not os.access(args.runner, os.X_OK):
        parser.error('--runner must be the built Linux Runner executable')
    if any(size < 2 for size in args.sizes) or len(set(args.sizes)) != len(args.sizes):
        parser.error('--sizes must contain distinct job counts of at least two')
    if len(set(args.seeds)) != len(args.seeds):
        parser.error('--seeds must be distinct')
    if not set(args.cpus) <= os.sched_getaffinity(0) or cpu_topology(args.cpus[0]) == cpu_topology(args.cpus[1]):
        parser.error('--cpus must supply available CPUs on separate cores')
    measure(args)


if __name__ == '__main__':
    main()
