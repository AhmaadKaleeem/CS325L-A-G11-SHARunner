"""Tamper tests for verify_results.py and seed tests for the EXP-01 workloads.

The tests use the small measured run in testdata/small. It has three workloads,
job counts 10 and 25, seeds 11 and 29, and two repeats. It came from the real Runner.
"""

import csv
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from statistics import mean

from workloads import BURST_DEMAND_MS, LONG_DEMAND_MS, SHORT_DEMAND_MS, generate, long_job_count

HERE = Path(__file__).parent
FIXTURE = HERE / 'testdata' / 'small'
VERIFY = HERE / 'verify_results.py'


def run_verify(directory):
    return subprocess.run([sys.executable, str(VERIFY), str(directory)], capture_output=True, text=True)


def read(directory, name):
    with (directory / name).open(newline='') as source:
        return list(csv.reader(source))


def edit(directory, name, change):
    """Apply change(header, rows) to a CSV file."""
    header, *rows = read(directory, name)
    change(header, rows)
    with (directory / name).open('w', newline='') as target:
        csv.writer(target).writerows([header, *rows])


def first_row(header, rows, **match):
    for row in rows:
        if all(row[header.index(column)] == value for column, value in match.items()):
            return row
    raise LookupError(match)


def set_cell(header, row, column, value):
    row[header.index(column)] = value


class VerifierTamper(unittest.TestCase):
    def setUp(self):
        self.tmp = Path(tempfile.mkdtemp())
        self.dir = self.tmp / 'r'
        shutil.copytree(FIXTURE, self.dir)

    def tearDown(self):
        shutil.rmtree(self.tmp)

    def reset(self):
        shutil.rmtree(self.dir)
        shutil.copytree(FIXTURE, self.dir)

    def assert_rejected(self, name, change):
        edit(self.dir, name, change)
        result = run_verify(self.dir)
        self.assertNotEqual(result.returncode, 0, result.stdout)
        self.assertIn('verification failed', result.stderr)

    def test_untouched_copy_passes(self):
        result = run_verify(self.dir)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn('Verified 96 paired policy trials', result.stdout)

    def test_missing_file_rejected(self):
        (self.dir / 'slices.csv').unlink()
        self.assertNotEqual(run_verify(self.dir).returncode, 0)

    def test_trial_row_removed_rejected(self):
        self.assert_rejected('trial_metrics.csv', lambda h, r: r.pop(5))

    def test_whole_repeat_removed_rejected(self):
        def drop_repeat(header, rows):
            rows[:] = [row for row in rows if not (row[header.index('repeat')] == '2'
                                                   and row[header.index('workload')] == 'mixed')]
        self.assert_rejected('trial_metrics.csv', drop_repeat)

    def test_slice_row_removed_rejected(self):
        self.assert_rejected('slices.csv', lambda h, r: r.pop(7))

    def test_job_metric_changed_rejected(self):
        self.assert_rejected('job_metrics.csv', lambda h, r: set_cell(h, r[3], 'wait_ms', '999.0'))

    def test_trial_means_changed_rejected(self):
        for column in ('mean_wait_ms', 'mean_turnaround_ms', 'mean_first_dispatch_ms', 'makespan_ms',
                       'throughput_jobs_per_s'):
            with self.subTest(column=column):
                self.reset()
                self.assert_rejected('trial_metrics.csv', lambda h, r: set_cell(h, r[2], column, '1.0'))

    def test_slice_count_changed_rejected(self):
        self.assert_rejected('trial_metrics.csv', lambda h, r: set_cell(h, r[0], 'slices', '1'))

    def test_workload_demand_changed_rejected(self):
        self.assert_rejected('workload.csv', lambda h, r: set_cell(h, r[2], 'demand_cpu_ms', '999'))

    def test_workload_arrival_changed_rejected(self):
        def shift(header, rows):
            row = first_row(header, rows, workload='spread', jobs='10', seed='11', job='5')
            set_cell(header, row, 'arrival_ms', str(int(row[header.index('arrival_ms')]) + 50))
        self.assert_rejected('workload.csv', shift)

    def test_workload_not_from_seed_rejected(self):
        def swap(header, rows):
            a = first_row(header, rows, workload='mixed', jobs='10', seed='11', job='1')
            b = first_row(header, rows, workload='mixed', jobs='10', seed='11', job='2')
            i = header.index('demand_cpu_ms')
            a[i], b[i] = b[i], a[i]
        self.assert_rejected('workload.csv', swap)

    def test_unknown_workload_kind_rejected(self):
        def rename(header, rows):
            for row in rows:
                if row[header.index('workload')] == 'mixed':
                    set_cell(header, row, 'workload', 'heavy')
        for name in ('workload.csv', 'slices.csv', 'job_metrics.csv', 'trial_metrics.csv'):
            edit(self.dir, name, rename)
        self.assertNotEqual(run_verify(self.dir).returncode, 0)

    def test_dispatch_order_swapped_rejected(self):
        def swap(header, rows):
            trial = {'workload': 'burst', 'jobs': '10', 'seed': '11', 'repeat': '1', 'policy': 'FCFS'}
            a = first_row(header, rows, job='1', **trial)
            b = first_row(header, rows, job='2', **trial)
            i = header.index('job')
            a[i], b[i] = b[i], a[i]
        self.assert_rejected('slices.csv', swap)

    def test_slice_ready_time_changed_rejected(self):
        def shift(header, rows):
            row = first_row(header, rows, workload='spread', jobs='10', seed='11', repeat='1', policy='FCFS')
            set_cell(header, row, 'ready_ns', str(int(row[header.index('ready_ns')]) + 1))
        self.assert_rejected('slices.csv', shift)

    def test_slice_budget_changed_rejected(self):
        def shrink(header, rows):
            row = first_row(header, rows, workload='burst', jobs='10', seed='11', repeat='1', policy='RR',
                            quantum_ms='50')
            set_cell(header, row, 'assigned_cpu_ns', '1000')
        self.assert_rejected('slices.csv', shrink)

    def test_summary_tamper_rejected(self):
        for column in ('mean_wait_ms', 'sd_seed_turnaround_ms', 'sd_repeat_wait_ms', 'mean_throughput_jobs_per_s',
                       'mean_makespan_ms', 'repeats', 'trials'):
            with self.subTest(column=column):
                self.reset()
                self.assert_rejected('summary.csv', lambda h, r: set_cell(h, r[-1], column, '1'))

    def test_summary_row_removed_rejected(self):
        self.assert_rejected('summary.csv', lambda h, r: r.pop())

    def test_summary_duplicate_row_rejected(self):
        self.assert_rejected('summary.csv', lambda h, r: r.__setitem__(1, list(r[0])))


class Workloads(unittest.TestCase):
    def test_same_seed_same_list(self):
        for kind in ('burst', 'spread', 'mixed'):
            self.assertEqual(generate(kind, 30, 11), generate(kind, 30, 11))
            self.assertNotEqual(generate(kind, 30, 11), generate(kind, 30, 12))

    def test_burst_arrives_at_zero(self):
        jobs = generate('burst', 50, 11)
        self.assertTrue(all(arrival == 0 for arrival, _ in jobs))
        self.assertTrue(all(BURST_DEMAND_MS[0] <= demand <= BURST_DEMAND_MS[1] for _, demand in jobs))

    def test_spread_arrives_over_a_window(self):
        jobs = generate('spread', 100, 11)
        arrivals = [arrival for arrival, _ in jobs]
        self.assertEqual(arrivals, sorted(arrivals))
        self.assertGreater(arrivals[-1], 0)
        self.assertLessEqual(arrivals[-1], round(0.9 * sum(demand for _, demand in jobs) / 2))
        self.assertGreater(len(set(arrivals)), 50)

    def test_mixed_has_few_long_jobs(self):
        for count in (10, 25, 50, 100, 200):
            jobs = generate('mixed', count, 29)
            longs = [demand for _, demand in jobs if demand >= LONG_DEMAND_MS[0]]
            shorts = [demand for _, demand in jobs if demand <= SHORT_DEMAND_MS[1]]
            self.assertEqual(len(longs), long_job_count(count))
            self.assertEqual(len(longs) + len(shorts), count)
            self.assertTrue(all(arrival == 0 for arrival, _ in jobs))
            self.assertTrue(all(demand <= LONG_DEMAND_MS[1] for demand in longs))

    def test_unknown_kind_rejected(self):
        with self.assertRaises(ValueError):
            generate('poisson', 10, 1)

    def test_fixture_workload_matches_seed(self):
        header, *rows = read(FIXTURE, 'workload.csv')
        groups = {}
        for row in rows:
            fields = dict(zip(header, row))
            groups.setdefault((fields['workload'], int(fields['jobs']), int(fields['seed'])), []).append(
                (int(fields['arrival_ms']), int(fields['demand_cpu_ms'])))
        self.assertEqual(len(groups), 12)
        for (kind, jobs, seed), stored in groups.items():
            self.assertEqual(stored, generate(kind, jobs, seed))

    def test_fixture_summary_mean_matches_trials(self):
        header, *trials = read(FIXTURE, 'trial_metrics.csv')
        summary_header, *summary = read(FIXTURE, 'summary.csv')
        for row in summary:
            fields = dict(zip(summary_header, row))
            values = [float(t[header.index('throughput_jobs_per_s')]) for t in trials
                      if (t[header.index('workload')], t[header.index('jobs')], t[header.index('policy')],
                          t[header.index('quantum_ms')]) ==
                      (fields['workload'], fields['jobs'], fields['policy'], fields['quantum_ms'])]
            self.assertEqual(len(values), int(fields['trials']))
            self.assertAlmostEqual(mean(values), float(fields['mean_throughput_jobs_per_s']), places=6)


if __name__ == '__main__':
    unittest.main()
