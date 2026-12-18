"""Tamper tests for verify_results.py and seed tests for the EXP-01 workload."""

import csv
import random
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).parent
RESULTS = HERE / 'results' / 'wsl-ahmad'
VERIFY = HERE / 'verify_results.py'
CPU_DEMAND_MS = (25, 130)


def run_verify(directory):
    return subprocess.run([sys.executable, str(VERIFY), str(directory)], capture_output=True, text=True)


def edit(directory, name, change):
    path = directory / name
    with path.open(newline='') as source:
        rows = list(csv.reader(source))
    change(rows)
    with path.open('w', newline='') as target:
        csv.writer(target).writerows(rows)


class VerifierTamper(unittest.TestCase):
    def setUp(self):
        self.tmp = Path(tempfile.mkdtemp())
        self.dir = self.tmp / 'r'
        shutil.copytree(RESULTS, self.dir)

    def tearDown(self):
        shutil.rmtree(self.tmp)

    def test_untouched_copy_passes(self):
        self.assertEqual(run_verify(self.dir).returncode, 0)

    def assert_rejected(self, name, change):
        edit(self.dir, name, change)
        self.assertNotEqual(run_verify(self.dir).returncode, 0)

    def test_missing_file_rejected(self):
        (self.dir / 'slices.csv').unlink()
        self.assertNotEqual(run_verify(self.dir).returncode, 0)

    def test_trial_row_removed_rejected(self):
        self.assert_rejected('trial_metrics.csv', lambda r: r.pop(5))

    def test_slice_row_removed_rejected(self):
        self.assert_rejected('slices.csv', lambda r: r.pop(7))

    def test_job_metric_changed_rejected(self):
        self.assert_rejected('job_metrics.csv', lambda r: r[3].__setitem__(5, '999.0'))

    def test_trial_mean_changed_rejected(self):
        self.assert_rejected('trial_metrics.csv', lambda r: r[2].__setitem__(4, '1.0'))

    def test_workload_demand_changed_rejected(self):
        self.assert_rejected('workload.csv', lambda r: r[2].__setitem__(4, '999'))

    def test_summary_csv_tamper_is_detected(self):
        # summary.csv holds the means that README quotes. Verifier must check it.
        self.assert_rejected('summary.csv', lambda r: r[-1].__setitem__(4, '1.0'))

    def test_workload_not_from_seed_is_detected(self):
        # Swap two demands. Traces stay consistent only if all files change, so
        # change workload and expect rejection through the trace budget check.
        def swap(rows):
            rows[1][4], rows[2][4] = rows[2][4], rows[1][4]
        self.assert_rejected('workload.csv', swap)


class Reproducibility(unittest.TestCase):
    def test_workload_matches_seed(self):
        with (RESULTS / 'workload.csv').open(newline='') as source:
            rows = list(csv.DictReader(source))
        groups = {}
        for row in rows:
            groups.setdefault((int(row['jobs']), int(row['seed'])), []).append(int(row['demand_cpu_ms']))
        for (jobs, seed), demands in groups.items():
            rng = random.Random(seed)
            self.assertEqual(demands, [rng.randint(*CPU_DEMAND_MS) for _ in range(jobs)])

    def test_same_seed_same_list(self):
        a = [random.Random(11).randint(*CPU_DEMAND_MS) for _ in range(5)]
        b = [random.Random(11).randint(*CPU_DEMAND_MS) for _ in range(5)]
        self.assertEqual(a, b)

    def test_summary_means_match_trials(self):
        with (RESULTS / 'trial_metrics.csv').open(newline='') as source:
            trials = list(csv.DictReader(source))
        with (RESULTS / 'summary.csv').open(newline='') as source:
            summary = list(csv.DictReader(source))
        for row in summary:
            vals = [float(t['mean_wait_ms']) for t in trials
                    if t['jobs'] == row['jobs'] and t['policy'] == row['policy']
                    and t['quantum_ms'] == row['quantum_ms']]
            self.assertEqual(len(vals), 3)
            self.assertAlmostEqual(sum(vals) / 3, float(row['mean_wait_ms']), places=6)


if __name__ == '__main__':
    unittest.main()
