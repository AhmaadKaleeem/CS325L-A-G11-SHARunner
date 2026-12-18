"""Check EXP-01 measurements independently of the experiment driver."""

import argparse
from collections import defaultdict, deque
import csv
from decimal import Decimal
from math import isclose
from pathlib import Path
from statistics import mean


NS_PER_MS = 1_000_000
POLICIES = {('FCFS', ''), ('RR', '10'), ('RR', '50'), ('RR', '100')}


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
    return int(row['jobs']), int(row['seed'])


def trial_key(row):
    return (*workload_key(row), row['policy'], row['quantum_ms'])


def group_rows(rows, key):
    groups = defaultdict(list)
    for row in rows:
        groups[key(row)].append(row)
    return groups


def ms_to_ns(value):
    return int(Decimal(value) * NS_PER_MS)


def matches(recorded, calculated, label):
    require(isclose(float(recorded), calculated, rel_tol=0, abs_tol=0.001),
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
    ready = deque(workload)
    remaining = workload.copy()
    busy = {}
    transitions = []
    for row in slices:
        transitions += [(row['assigned_ns'], 1, row['dispatch_index'], row),
                        (row['observed_ns'], 0, row['dispatch_index'], row)]
    dispatch_index = slices[0]['dispatch_index']
    for _, dispatch, index, row in sorted(transitions, key=lambda event: event[:3]):
        job, slot, budget = row['job'], row['slot'], row['assigned_cpu_ns']
        if dispatch:
            require(index == dispatch_index, f'{label}: incorrect dispatch index {index}')
            dispatch_index += 1
            require(ready and job == ready.popleft(), f'{label}: queue order at job {job}')
            require(slot not in busy, f'{label}: slot {slot} accepted two assignments')
            expected = min(remaining[job], quantum_ns) if quantum_ns else remaining[job]
            require(budget == expected > 0, f'{label}: wrong budget for job {job}')
            busy[slot] = job
        else:
            require(busy.pop(slot, None) == job, f'{label}: unexpected completion for job {job}')
            remaining[job] -= budget
            if remaining[job]:
                ready.append(job)
    require(not busy and not ready and not any(remaining.values()), f'{label}: unfinished job')


def verify_trial(key, source, slices, records, summary):
    label = str(key)
    workload = {row['job']: ms_to_ns(row['demand_cpu_ms']) for row in source}
    require(len(workload) == len(source) == key[0], f'{label}: workload size/IDs')
    require(all(ms_to_ns(row['arrival_ms']) == 0 for row in source), f'{label}: expected burst at 0 ms')
    require(all(budget > 0 for budget in workload.values()), f'{label}: nonpositive CPU demand')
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
    verify_order(slices, workload, int(key[3]) * NS_PER_MS if key[3] else 0, label)
    job_slices = group_rows(slices, lambda row: row['job'])
    measured = defaultdict(list)
    for job, record in records.items():
        previous_end = wait = service = 0
        chunks = job_slices[job]
        require(bool(chunks), f'{label}: job {job} never ran')
        for row in chunks:
            require(row['ready_ns'] == previous_end, f'{label}: invalid ready time for job {job}')
            wait += row['started_ns'] - previous_end
            service += row['finished_ns'] - row['started_ns']
            previous_end = row['finished_ns']
        require(previous_end == wait + service, f'{label}: turnaround identity for job {job}')
        require(int(record['slices']) == len(chunks), f'{label}: wrong slice count for job {job}')
        values = {'wait_ms': wait, 'turnaround_ms': previous_end,
                  'first_dispatch_ms': chunks[0]['started_ns'], 'service_wall_ms': service}
        for field, ns in values.items():
            value = ns / NS_PER_MS
            matches(record[field], value, f'{label}, job {job}, {field}')
            measured[field].append(value)

    require(int(summary['slices']) == len(slices) and int(summary['peak_slots']) == peak,
            f'{label}: incorrect trial slice count or peak')
    for field in ('wait_ms', 'turnaround_ms', 'first_dispatch_ms'):
        matches(summary[f'mean_{field}'], mean(measured[field]), f'{label}, mean {field}')


def verify_summary(directory, summaries):
    groups = defaultdict(list)
    for key, row in summaries.items():
        groups[key[0], key[2], key[3]].append(row)
    rows = read_rows(directory, 'summary.csv')
    require(len(rows) == len(groups), 'summary.csv: wrong number of rows')
    for row in rows:
        trials = groups.get((int(row['jobs']), row['policy'], row['quantum_ms']))
        require(trials is not None and int(row['trials']) == len(trials),
                'summary.csv: unknown group or trial count')
        for field in ('wait_ms', 'turnaround_ms', 'first_dispatch_ms'):
            matches(row[f'mean_{field}'], mean(float(t[f'mean_{field}']) for t in trials),
                    f"summary.csv {row['jobs']} {row['policy']} {row['quantum_ms']}, mean {field}")


def verify(directory):
    workloads = group_rows(read_rows(directory, 'workload.csv'), workload_key)
    slices = group_rows(read_rows(directory, 'slices.csv'), trial_key)
    jobs = group_rows(read_rows(directory, 'job_metrics.csv'), trial_key)
    summaries = unique_rows(read_rows(directory, 'trial_metrics.csv'), trial_key)
    sizes, seeds = {size for size, _ in workloads}, {seed for _, seed in workloads}
    require(set(workloads) == {(size, seed) for size in sizes for seed in seeds},
            'job counts and seeds do not form a complete grid')
    expected = {(*ident, *policy) for ident in workloads for policy in POLICIES}
    require(expected and expected == set(slices) == set(jobs) == set(summaries),
            'missing or unexpected trials in paired matrix')
    for key in sorted(expected):
        records = unique_rows(jobs[key], lambda row: row['job'])
        verify_trial(key, workloads[key[:2]], slices[key], records, summaries[key])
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
    print('Queue order, CPU budgets, two-slot overlap, and all reported means match the traces.')


if __name__ == '__main__':
    main()
