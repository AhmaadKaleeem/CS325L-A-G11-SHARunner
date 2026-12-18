"""Measure two-slot FCFS and Round Robin using real WSL Runner workers."""

import argparse
import csv
import heapq
import hashlib
import json
import os
import platform
import random
import select
import subprocess
from dataclasses import dataclass
from datetime import datetime, timezone
from pathlib import Path
from statistics import mean
from time import monotonic_ns, sleep

from runner_session import RunnerSession, read_slice, run_slice
from workloads import BURST_DEMAND_MS, KINDS, LONG_DEMAND_MS, LONG_FRACTION, SHORT_DEMAND_MS, SPREAD_LOAD, generate


NS_PER_MS = 1_000_000
POLICIES = (('FCFS', None), ('RR', 10), ('RR', 50), ('RR', 100))
WORKER_TIMEOUT_S = 3600
SELECT_STALL_S = 10


@dataclass
class Job:
    number: int
    remaining_ns: int
    ready_ns: int = 0
    arrival_ns: int = 0
    wait_ns: int = 0
    first_ns: int = 0
    service_ns: int = 0
    slices: int = 0


def run_trial(sockets, workload, quantum_ms, trace):
    """Run one policy on one job list. Return job rows, peak overlap, slice count and makespan."""
    arrivals = [(arrival * NS_PER_MS, number, demand * NS_PER_MS)
                for number, (arrival, demand) in enumerate(workload, 1)]
    next_arrival = 0
    ready = []
    active = {}
    completed = []
    dispatch_count = 0
    origin = monotonic_ns()
    boundaries = []
    last_finish_ns = 0

    while next_arrival < len(arrivals) or ready or active:
        for slot, connection in enumerate(sockets):
            if connection in active:
                continue
            assigned = monotonic_ns() - origin
            while next_arrival < len(arrivals) and arrivals[next_arrival][0] <= assigned:
                arrival_ns, number, demand_ns = arrivals[next_arrival]
                heapq.heappush(ready, (arrival_ns, number, Job(number, demand_ns, arrival_ns, arrival_ns)))
                next_arrival += 1
            if not ready:
                continue
            _, _, job = heapq.heappop(ready)
            budget = job.remaining_ns
            if quantum_ms is not None:
                budget = min(budget, quantum_ms * NS_PER_MS)
            dispatch_count += 1
            run_slice(connection, budget)
            active[connection] = (slot, job, budget, dispatch_count, assigned)

        wait_s = SELECT_STALL_S
        if next_arrival < len(arrivals):
            until_ns = arrivals[next_arrival][0] - (monotonic_ns() - origin)
            wait_s = min(wait_s, max(0, until_ns) / 1e9)
        if not active:
            sleep(wait_s)
            continue
        readable, _, _ = select.select(list(active), [], [], wait_s)
        if not readable:
            if wait_s < SELECT_STALL_S:
                continue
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
            last_finish_ns = max(last_finish_ns, finished_ns)
            if job.remaining_ns:
                job.ready_ns = finished_ns
                heapq.heappush(ready, (finished_ns, job.number, job))
            else:
                completed.append([job.number, job.wait_ns / NS_PER_MS, (finished_ns - job.arrival_ns) / NS_PER_MS,
                                  (job.first_ns - job.arrival_ns) / NS_PER_MS, job.service_ns / NS_PER_MS, job.slices])

    concurrent = peak = 0
    for _, delta in sorted(boundaries):
        concurrent += delta
        peak = max(concurrent, peak)
    if peak != 2:
        raise ValueError(f'Expected two overlapping CPU slices, observed peak {peak}')
    makespan_ms = (last_finish_ns - arrivals[0][0]) / NS_PER_MS
    return sorted(completed), peak, dispatch_count, makespan_ms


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


def load_sample():
    return {'utc': datetime.now(timezone.utc).isoformat(), 'loadavg': Path('/proc/loadavg').read_text().split()[:3]}


def read_environment(args):
    repo = Path(__file__).resolve().parents[2]
    cpuinfo = Path('/proc/cpuinfo').read_text().splitlines()
    model = next((line.split(':', 1)[1].strip() for line in cpuinfo if line.startswith('model name')), '')
    quota_files = [Path('/sys/fs/cgroup/cpu.max'), Path('/sys/fs/cgroup/cpu/cpu.cfs_quota_us')]
    status = subprocess.check_output(['git', 'status', '--short'], cwd=repo, text=True).splitlines()
    return {
        'status': 'running', 'started_utc': datetime.now(timezone.utc).isoformat(),
        'kernel': platform.release(), 'machine': platform.machine(), 'python': platform.python_version(),
        'cpu_model': model, 'nproc': os.cpu_count(), 'allowed_cpus': sorted(os.sched_getaffinity(0)),
        'worker_cpus': args.cpus,
        'worker_core_ids': [cpu_topology(cpu) for cpu in args.cpus],
        'cpu_quota': {str(path): path.read_text().strip() for path in quota_files if path.is_file()},
        'git_head': git_revision(repo), 'git_dirty': bool(status), 'git_status': status,
        'runner_binary_sha256': file_sha256(args.runner),
        'harness_sha256': {path.name: file_sha256(path) for path in sorted(Path(__file__).parent.glob('*.py'))},
        'workloads': args.workloads, 'job_counts': args.sizes, 'seeds': args.seeds, 'repeats': args.repeats,
        'demand_ms': {'burst': BURST_DEMAND_MS, 'spread': BURST_DEMAND_MS,
                      'mixed_short': SHORT_DEMAND_MS, 'mixed_long': LONG_DEMAND_MS},
        'mixed_long_fraction': LONG_FRACTION,
        'arrivals': {'burst': 'all jobs at 0 ms',
                     'spread': f'uniform integer ms over [0, {SPREAD_LOAD} x total demand / 2 slots]',
                     'mixed': 'all jobs at 0 ms, shuffled order'},
        'policies': POLICIES, 'slots': 2,
        'ready_queue': 'FIFO by ready time; ties by job number',
        'quantum_clock': 'worker process CPU time', 'metrics_clock': 'shared Linux monotonic time',
        'worker_timeout_s': WORKER_TIMEOUT_S, 'sessions': 'one Runner session per workload and job count',
        'load_samples': [load_sample()], 'runner_worker_pids': [], 'trial_order': [],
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
             (args.output / 'trial_metrics.csv').open('w', newline='') as trial_file:
            workload_out = csv_header(workload_file, 'workload,jobs,seed,job,arrival_ms,demand_cpu_ms')
            prefix = 'workload,jobs,seed,repeat,policy,quantum_ms,'
            slices_out = csv_header(slice_file, prefix + 'dispatch_index,slot,job,assigned_cpu_ns,ready_ns,'
                                   'assigned_ns,started_ns,finished_ns,observed_ns,used_cpu_ns')
            jobs_out = csv_header(job_file, prefix + 'job,wait_ms,turnaround_ms,first_dispatch_ms,service_wall_ms,slices')
            trial_out = csv_header(trial_file, prefix + 'mean_wait_ms,mean_turnaround_ms,mean_first_dispatch_ms,'
                                   'makespan_ms,throughput_jobs_per_s,peak_slots,slices')
            for kind in args.workloads:
                for jobs in args.sizes:
                    with RunnerSession(args.runner, tuple(args.cpus), WORKER_TIMEOUT_S) as session:
                        metadata['runner_worker_pids'].append(session.worker_pids)
                        save_metadata()
                        for seed in args.seeds:
                            workload = generate(kind, jobs, seed)
                            workload_out.writerows((kind, jobs, seed, n, arrival, demand)
                                                   for n, (arrival, demand) in enumerate(workload, 1))
                            for repeat in range(1, args.repeats + 1):
                                order = list(POLICIES)
                                random.Random(f'{kind}/{jobs}/{seed}/{repeat}').shuffle(order)
                                for policy, quantum in order:
                                    trial = (kind, jobs, seed, repeat, policy, quantum)
                                    metadata['trial_order'].append(trial)
                                    rows, peak, slices, makespan = run_trial(
                                        session.sockets, workload, quantum, PrefixedWriter(slices_out, trial))
                                    jobs_out.writerows([*trial, *row] for row in rows)
                                    wait, turnaround, first = (mean(row[i] for row in rows) for i in (1, 2, 3))
                                    throughput = jobs / (makespan / 1000)
                                    trial_out.writerow([*trial, wait, turnaround, first, makespan, throughput, peak, slices])
                                    for file in (workload_file, slice_file, job_file, trial_file):
                                        file.flush()
                                    print(f'{kind:6s} {jobs:3d} jobs, seed {seed:3d}, rep {repeat}, {policy} {quantum or "-":>3}: '
                                          f'wait {wait:8.2f} ms, turnaround {turnaround:8.2f} ms, '
                                          f'{throughput:6.2f} jobs/s', flush=True)
                    metadata['load_samples'].append(load_sample())
                    save_metadata()
        metadata['status'] = 'measured'
        metadata['worker_exit'] = 'two EXIT:0 results and clean Runner shutdown for every session'
    except BaseException as exc:
        metadata['status'] = 'failed'
        metadata['error'] = repr(exc)
        raise
    finally:
        metadata['load_samples'].append(load_sample())
        metadata['finished_utc'] = datetime.now(timezone.utc).isoformat()
        save_metadata()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--runner', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--sizes', type=int, nargs='+', default=[10, 25, 50, 100, 200])
    parser.add_argument('--seeds', type=int, nargs='+', default=[11, 29, 47])
    parser.add_argument('--cpus', type=int, nargs=2, default=[0, 2])
    parser.add_argument('--workloads', nargs='+', choices=KINDS, default=['burst'],
                        help='burst: all jobs at 0 ms. spread: arrivals over a window. mixed: short jobs and a few long jobs.')
    parser.add_argument('--repeats', type=int, default=1, help='runs of each trial; the summary reports SD across repeats')
    args = parser.parse_args()
    args.runner = args.runner.resolve()
    if not args.runner.is_file() or not os.access(args.runner, os.X_OK):
        parser.error('--runner must be the built Linux Runner executable')
    if any(size < 2 for size in args.sizes) or len(set(args.sizes)) != len(args.sizes):
        parser.error('--sizes must contain distinct job counts of at least two')
    if len(set(args.seeds)) != len(args.seeds) or len(set(args.workloads)) != len(args.workloads):
        parser.error('--seeds and --workloads must be distinct')
    if args.repeats < 1:
        parser.error('--repeats must be at least one')
    if not set(args.cpus) <= os.sched_getaffinity(0) or cpu_topology(args.cpus[0]) == cpu_topology(args.cpus[1]):
        parser.error('--cpus must supply available CPUs on separate cores')
    measure(args)


if __name__ == '__main__':
    main()
