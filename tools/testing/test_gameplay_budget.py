import unittest

from gameplay_budget import TARGETS, assess, endurance


class BudgetTests(unittest.TestCase):
    def test_save_regression_and_incompatible_workloads(self):
        run = dict(build="old", hardware=["gpu"], workload="50k",
                   metrics={k: v[0] / 2 for k, v in TARGETS.items()})
        run["metrics"]["gallerySaveMs"] = 93
        self.assertEqual(assess(run, run)[0], 0)
        slower = dict(run, build="dev", metrics=dict(run["metrics"], gallerySaveMs=497))
        self.assertEqual(assess(slower, run)[0], 1)
        self.assertEqual(assess(dict(slower, workload="1k"), run)[0], 2)
        self.assertEqual(assess(dict(run, metrics={}), run)[0], 2)
        self.assertEqual(assess(dict(run, metrics=dict(run["metrics"], ackP95Ms=80)), run)[0], 1)

    def test_simulated_endurance(self):
        meta = dict(hours=8, gap=30)
        samples = [dict(seconds=t, rotation=t, privateMiB=100, handles=20,
                        threads=4, gpuMiB=30) for t in range(5, 28801, 5)]
        self.assertEqual(endurance(meta, samples)[0], 0)
        self.assertEqual(endurance(meta, samples[:-1])[0], 2)
        samples[80]["gpuMiB"] = None
        self.assertEqual(endurance(meta, samples)[0], 2)
        for s in samples[-60:]:
            s["privateMiB"] += 100
        self.assertIn("privateMiB", endurance(meta, samples)[1]["failed"])
        for s in samples[10:20]:
            s["rotation"] = samples[9]["rotation"]
        self.assertEqual(endurance(meta, samples)[1], ["recording stalled"])


if __name__ == "__main__":
    unittest.main()
