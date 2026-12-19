import tempfile
import unittest
from pathlib import Path

from experiment import run_all, simulate
from verify_results import verify
from workloads import generate


class Exp03Tests(unittest.TestCase):
    def test_est_len_matches_tests_times_tl(self):
        wl = generate("steady", 30, 11)
        for j in wl:
            self.assertEqual(j["est_len_ms"], j["test_count"] * j["tl_ms"])

    def test_sjf_beats_priority_on_mean_wait_in_burst(self):
        wl = generate("burst", 100, 11)
        sjf = simulate(wl, "sjf", slots=2)
        prio = simulate(wl, "priority_aging_2000", slots=2)
        mean_sjf = sum(r["wait_ms"] for r in sjf) / len(sjf)
        mean_prio = sum(r["wait_ms"] for r in prio) / len(prio)
        self.assertLess(mean_sjf, mean_prio)

    def test_end_to_end_verify(self):
        with tempfile.TemporaryDirectory() as tmp:
            out = Path(tmp)
            run_all(out, slots=2)
            verify(out, slots=2)


if __name__ == "__main__":
    unittest.main()
