"""Check EXP-01 measurements independently of the experiment driver."""

import argparse
from collections import defaultdict
import csv
from decimal import Decimal
from math import isclose
from pathlib import Path
from statistics import mean, stdev

from workloads import KINDS, generate


NS_PER_MS = 1_000_000
POLICIES = {('FCFS', ''), ('RR', '10'), ('RR', '50'), ('RR', '100')}
# Summary base name -> column that holds it in trial_metrics.csv.
TRIAL_COLUMN = {'wait_ms': 'mean_wait_ms', 'turnaround_ms': 'mean_turnaround_ms',
                'first_dispatch_ms': 'mean_first_dispatch_ms', 'makespan_ms': 'makespan_ms',
                'throughput_jobs_per_s': 'throughput_jobs_per_s'}


def require(condition, message):
    if not condition:
        raise ValueError(message)


def unique_rows(rows, key):
    indexed = {}
    for row in rows:
        ident = key(row)
        require(ident not in indexed, f'duplicate record {ident}')
        indexed[ident] = row
    return indexed


def read_rows(directory, name):
    with (directory / name).open(newline='', encoding='utf-8') as source:
        return list(csv.DictReader(source))


def workload_key(row):
    return row['workload'], int(row['jobs']), int(row['seed'])


def trial_key(row):
    return (*workload_key(row), int(row['repeat']), row['policy'], row['quantum_ms'])


def group_rows(rows, key):
    groups = defaultdict(list)
    for row in rows:
        groups[key(row)].append(row)
    return groups


def ms_to_ns(value):
    return int(Decimal(value) * NS_PER_MS)


def matches(recorded, calculated, label):
    require(isclose(float(recorded), calculated, rel_tol=1e-9, abs_tol=0.001),
            f'{label}: expected {calculated:.6f}, received {recorded}')


def observe_peak(slices, label):
    transitions = []
    for row in slices:
        transitions += [(row['started_ns'], 1), (row['finished_ns'], -1)]
    active = peak = 0
    for _, change in sorted(transitions):
        active += change
        require(0 <= active <= 2, f'{label}: trace exceeded the two-slot bound')
        peak = max(peak, active)
    require(active == 0 and peak == 2, f'{label}: the trace did not use both slots')
    return peak


def verify_order(slices, workload, quantum_ns, label):
    """Replay the dispatches. Each one must take the FIFO head of the jobs the controller could see.

    A job is visible from its arrival, or from the moment the controller observed its last slice.
    The head is the visible job with the earliest ready time. Job number breaks ties.
    """
    remaining = {job: demand for job, (_, demand) in workload.items()}
    visible = {job: (arrival, arrival) for job, (arrival, _) in workload.items()}
    slot_free = {0: 0, 1: 0}
    dispatch_index = slices[0]['dispatch_index']
    for row in slices:
        job, slot, budget, assigned = row['job'], row['slot'], row['assigned_cpu_ns'], row['assigned_ns']
        require(row['dispatch_index'] == dispatch_index, f'{label}: incorrect dispatch index {row["dispatch_index"]}')
        dispatch_index += 1
        require(slot_free[slot] <= assigned, f'{label}: slot {slot} accepted two assignments')
        head = min(((visible[other][1], other) for other in remaining
                    if remaining[other] and visible[other][0] <= assigned), default=None)
        require(head is not None and head[1] == job, f'{label}: queue order at job {job}')
        require(row['ready_ns'] == head[0], f'{label}: invalid ready time for job {job}')
        expected = min(remaining[job], quantum_ns) if quantum_ns else remaining[job]
        require(budget == expected > 0, f'{label}: wrong budget for job {job}')
        remaining[job] -= budget
        visible[job] = (row['observed_ns'], row['finished_ns'])
        slot_free[slot] = row['observed_ns']
    require(not any(remaining.values()), f'{label}: unfinished job')


def verify_trial(key, source, slices, records, summary):
    label = str(key)
    workload = {row['job']: (ms_to_ns(row['arrival_ms']), ms_to_ns(row['demand_cpu_ms'])) for row in source}
    require(len(workload) == len(source) == key[1], f'{label}: workload size/IDs')
    require(all(demand > 0 and arrival >= 0 for arrival, demand in workload.values()),
            f'{label}: nonpositive CPU demand or negative arrival')
    require(set(records) == set(workload), f'{label}: job metrics do not match workload')
    require(bool(slices), f'{label}: empty slice trace')

    numeric = ('dispatch_index', 'slot', 'assigned_cpu_ns', 'ready_ns', 'assigned_ns',
               'started_ns', 'finished_ns', 'observed_ns', 'used_cpu_ns')
    slices = [{**row, **{column: int(row[column]) for column in numeric}} for row in slices]
    slices.sort(key=lambda row: row['dispatch_index'])
    require(slices[0]['dispatch_index'] in (0, 1), f'{label}: dispatch index must start at 0 or 1')
    for row in slices:
        require(row['job'] in workload and row['slot'] in (0, 1), f'{label}: unknown job or slot')
        require(0 <= row['ready_ns'] <= row['assigned_ns'] <= row['started_ns'] <
                row['finished_ns'] <= row['observed_ns'], f'{label}: invalid timing chain {row}')
        require(row['used_cpu_ns'] >= row['assigned_cpu_ns'] > 0, f'{label}: invalid CPU budget')

    peak = observe_peak(slices, label)
    verify_order(slices, workload, int(key[5]) * NS_PER_MS if key[5] else 0, label)
    job_slices = group_rows(slices, lambda row: row['job'])
    measured = defaultdict(list)
    for job, record in records.items():
        arrival = workload[job][0]
        previous_end = arrival
        wait = service = 0
        chunks = job_slices[job]
        require(bool(chunks), f'{label}: job {job} never ran')
        for row in chunks:
            require(row['ready_ns'] == previous_end, f'{label}: invalid ready time for job {job}')
            wait += row['started_ns'] - previous_end
            service += row['finished_ns'] - row['started_ns']
            previous_end = row['finished_ns']
        require(previous_end - arrival == wait + service, f'{label}: turnaround identity for job {job}')
        require(int(record['slices']) == len(chunks), f'{label}: wrong slice count for job {job}')
        values = {'wait_ms': wait, 'turnaround_ms': previous_end - arrival,
                  'first_dispatch_ms': chunks[0]['started_ns'] - arrival, 'service_wall_ms': service}
        for field, ns in values.items():
            value = ns / NS_PER_MS
            matches(record[field], value, f'{label}, job {job}, {field}')
            measured[field].append(value)

    require(int(summary['slices']) == len(slices) and int(summary['peak_slots']) == peak,
            f'{label}: incorrect trial slice count or peak')
    for field in ('wait_ms', 'turnaround_ms', 'first_dispatch_ms'):
        matches(summary[f'mean_{field}'], mean(measured[field]), f'{label}, mean {field}')
    makespan = (max(row['finished_ns'] for row in slices) - min(arrival for arrival, _ in workload.values())) / NS_PER_MS
    matches(summary['makespan_ms'], makespan, f'{label}, makespan')
    matches(summary['throughput_jobs_per_s'], len(workload) / (makespan / 1000), f'{label}, throughput')


def spread(values):
    return stdev(values) if len(values) > 1 else None


def verify_summary(directory, trials):
    """Recompute every summary.csv statistic from trial_metrics.csv."""
    groups = defaultdict(list)
    for key, row in trials.items():
        groups[key[0], key[1], key[4], key[5]].append((key[2], key[3], row))
    rows = read_rows(directory, 'summary.csv')
    require(len(rows) == len(groups), 'summary.csv: wrong number of rows')
    seen = set()
    for row in rows:
        ident = (row['workload'], int(row['jobs']), row['policy'], row['quantum_ms'])
        require(ident in groups and ident not in seen, 'summary.csv: unknown or duplicate group')
        seen.add(ident)
        members = groups[ident]
        by_seed = defaultdict(list)
        for seed, _, trial in members:
            by_seed[seed].append(trial)
        repeats = {len(runs) for runs in by_seed.values()}
        require(repeats == {int(row['repeats'])} and int(row['seeds']) == len(by_seed)
                and int(row['trials']) == len(members), f'summary.csv {ident}: wrong seed, repeat or trial count')
        for base, column in TRIAL_COLUMN.items():
            per_seed = {seed: [float(t[column]) for t in runs] for seed, runs in by_seed.items()}
            seed_means = [mean(values) for values in per_seed.values()]
            repeat_sds = [spread(values) for values in per_seed.values()]
            expected = {f'mean_{base}': mean(seed_means), f'sd_seed_{base}': spread(seed_means),
                        f'sd_repeat_{base}': None if None in repeat_sds else mean(repeat_sds)}
            for name, value in expected.items():
                if value is None:
                    require(row[name] == '', f'summary.csv {ident}, {name}: expected blank')
                else:
                    matches(row[name], value, f'summary.csv {ident}, {name}')


def verify(directory):
    workloads = group_rows(read_rows(directory, 'workload.csv'), workload_key)
    slices = group_rows(read_rows(directory, 'slices.csv'), trial_key)
    jobs = group_rows(read_rows(directory, 'job_metrics.csv'), trial_key)
    summaries = unique_rows(read_rows(directory, 'trial_metrics.csv'), trial_key)
    kinds = {kind for kind, _, _ in workloads}
    sizes = {size for _, size, _ in workloads}
    seeds = {seed for _, _, seed in workloads}
    repeat_count = max((key[3] for key in summaries), default=0)
    require(kinds <= set(KINDS), 'unknown workload kind')
    require(set(workloads) == {(kind, size, seed) for kind in kinds for size in sizes for seed in seeds},
            'workloads, job counts and seeds do not form a complete grid')
    for ident, rows in workloads.items():
        rows.sort(key=lambda row: int(row['job']))
        stored = [(row['job'], ms_to_ns(row['arrival_ms']) // NS_PER_MS, ms_to_ns(row['demand_cpu_ms']) // NS_PER_MS)
                  for row in rows]
        regenerated = [(str(number), arrival, demand)
                       for number, (arrival, demand) in enumerate(generate(ident[0], ident[1], ident[2]), 1)]
        require(stored == regenerated, f'{ident}: workload does not match its seed')
        for row in rows:
            row['job'] = int(row['job'])
    expected = {(*ident, repeat, *policy) for ident in workloads
                for repeat in range(1, repeat_count + 1) for policy in POLICIES}
    require(expected and expected == set(slices) == set(jobs) == set(summaries),
            'missing or unexpected trials in paired matrix')
    for key in sorted(expected):
        records = unique_rows(jobs[key], lambda row: int(row['job']))
        for row in slices[key]:
            row['job'] = int(row['job'])
        verify_trial(key, workloads[key[:3]], slices[key], records, summaries[key])
    verify_summary(directory, summaries)
    return len(expected), sum(map(len, jobs.values())), sum(map(len, slices.values()))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('result_directory', type=Path)
    args = parser.parse_args()
    try:
        trials, jobs, slices = verify(args.result_directory)
    except (OSError, ValueError, KeyError, ArithmeticError) as exc:
        parser.exit(1, f'EXP-01 verification failed: {exc}\n')
    print(f'Verified {trials} paired policy trials, {jobs} job results and {slices} measured slices.')
    print('Workloads, queue order, CPU budgets, two-slot overlap, makespan, throughput and all summary '
          'statistics match the traces.')


if __name__ == '__main__':
    main()
