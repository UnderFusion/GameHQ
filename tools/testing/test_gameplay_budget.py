import json
from pathlib import Path
import tempfile
import unittest

from gameplay_budget import TARGETS, assess, endurance, evaluate_files, normalized_metrics

IDENTITY = dict(build="b1", hardware=["cpu", "gpu"], workload="50k")


def benchmark():
    metrics = {k: v[0] / 2 for k, v in TARGETS.items() if k != "idleCpuCorePct"}
    return dict(IDENTITY, idleCpuUnit="core-percent", logicalProcessors=8, elapsedSeconds=60,
                metrics=dict(metrics, idleCpuPct=.5))


def recording(hours=8, gap=30, **identity):
    return dict(IDENTITY, **identity, hours=hours, gap=gap)


def simulated(meta, step=30):
    return [dict(seconds=t, rotation=t, privateMiB=100, handles=20,
                 threads=4, gpuMiB=30) for t in range(step, meta["hours"] * 3600 + 1, step)]


class BudgetTests(unittest.TestCase):
    def test_save_regression_and_incompatible_workloads(self):
        run = benchmark()
        run["metrics"]["gallerySaveMs"] = 93
        self.assertEqual(assess(run, run)[0], 0)
        slower = dict(run, build="dev", metrics=dict(run["metrics"], gallerySaveMs=497))
        self.assertEqual(assess(slower, run)[0], 1)
        self.assertEqual(assess(dict(slower, workload="1k"), run)[0], 2)
        self.assertEqual(assess(dict(run, metrics={}), run)[0], 2)
        self.assertEqual(assess(dict(run, metrics=dict(run["metrics"], ackP95Ms=80)), run)[0], 1)

    def test_malformed_run_reports(self):
        good = benchmark()
        self.assertEqual(assess(["not", "a", "run"])[0], 2)
        self.assertEqual(assess(None)[0], 2)
        self.assertEqual(assess(dict(good, metrics=["idleCpuPct"]))[0], 2)
        self.assertEqual(assess(good, ["not", "a", "run"])[0], 2)
        self.assertEqual(assess(dict(good, build=""))[0], 2)

    def test_idle_cpu_units(self):
        base = benchmark()
        for cores in (4, 16):
            sample = dict(base, logicalProcessors=cores, idleCpuUnit="machine-percent",
                          metrics=dict(base["metrics"], idleCpuPct=.5 / cores))
            self.assertEqual(normalized_metrics(sample)["idleCpuCorePct"], .5)
            self.assertEqual(assess(sample, base)[0], 0)
        seconds = dict(base, idleCpuUnit="process-seconds", metrics=dict(base["metrics"], idleCpuSeconds=.3))
        self.assertEqual(assess(seconds, base)[0], 0)
        self.assertEqual(assess(dict(seconds, elapsedSeconds=30), base)[0], 1)
        for key in ("idleCpuUnit", "logicalProcessors", "elapsedSeconds"):
            legacy = base.copy()
            del legacy[key]
            self.assertEqual(assess(base, legacy)[0], 2)
        for bad in (dict(base, idleCpuUnit="unknown"), dict(base, logicalProcessors=True),
                    dict(base, elapsedSeconds=0), dict(base, idleCpuUnit="process-seconds")):
            self.assertEqual(assess(bad)[0], 2)

    def test_simulated_endurance(self):
        meta = recording()
        samples = simulated(meta, step=5)
        self.assertEqual(endurance(meta, samples)[0], 0)
        self.assertEqual(endurance(meta, samples[:-1])[0], 2)
        samples[80]["gpuMiB"] = None
        self.assertEqual(endurance(meta, samples)[0], 2)
        samples[80]["gpuMiB"] = 30
        for s in samples[-60:]:
            s["privateMiB"] += 100
        self.assertIn("privateMiB", endurance(meta, samples)[1]["failed"])
        for s in samples[10:20]:
            s["rotation"] = samples[9]["rotation"]
        self.assertEqual(endurance(meta, samples)[1], ["recording stalled"])

    def test_endurance_requires_identity_and_range(self):
        meta = recording()
        samples = simulated(meta)
        for key in ("build", "hardware", "workload"):
            self.assertEqual(endurance(dict(meta, **{key: ""}), samples)[0], 2)
            self.assertEqual(endurance(dict(meta, **{key: " "}), samples)[0], 2)
            self.assertEqual(endurance(dict(meta, **{key: True}), samples)[0], 2)
        self.assertEqual(endurance({"hours": 8, "gap": 30}, samples)[0], 2)
        self.assertEqual(endurance(dict(meta, hours=4), simulated(recording(hours=4)))[0], 2)
        self.assertEqual(endurance(dict(meta, hours=25), simulated(recording(hours=25)))[0], 2)
        self.assertEqual(endurance(dict(meta, gap=5), samples)[0], 2)
        self.assertEqual(endurance(dict(meta, gap=28800), samples)[0], 2)
        self.assertEqual(endurance(dict(meta, gap=28800),
                                  [samples[-1]])[0], 2)
        self.assertEqual(endurance(meta, [])[0], 2)
        self.assertEqual(endurance(meta, ["loud"])[0], 2)

    def test_endurance_requires_full_coverage_and_fields(self):
        meta = recording()
        samples = simulated(meta)
        self.assertEqual(endurance(meta, samples)[0], 0)
        self.assertEqual(endurance(meta, samples[1:])[0], 2)
        self.assertEqual(endurance(meta, samples[:8])[0], 2)
        missing = [dict(s) for s in samples]
        del missing[3]["rotation"]
        self.assertEqual(endurance(meta, missing)[0], 2)
        self.assertEqual(endurance(meta, [dict(samples[0], handles=None)] + samples[1:])[0], 2)
        broken = [dict(s) for s in samples]
        broken[5]["seconds"] = "later"
        self.assertEqual(endurance(meta, broken)[0], 2)
        backwards = [dict(s) for s in samples]
        backwards[7]["seconds"] = backwards[6]["seconds"]
        self.assertEqual(endurance(meta, backwards)[0], 2)

    def test_evidence_files_decode_and_reject(self):
        meta = recording()
        lines = [json.dumps(meta)] + [json.dumps(s) for s in simulated(meta)]
        run = benchmark()
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            good = root / "soak.jsonl"
            good.write_text("\n".join(lines), encoding="utf-8")
            self.assertEqual(evaluate_files([str(good)])[0], 0)

            cut = root / "cut.jsonl"
            cut.write_text("\n".join(lines[:-1]) + "\n" + lines[-1][:18], encoding="utf-8")
            self.assertEqual(evaluate_files([str(cut)])[0], 2)

            incomplete = root / "incomplete.jsonl"
            incomplete.write_text("\n".join(lines[:9]), encoding="utf-8")
            self.assertEqual(evaluate_files([str(incomplete)])[0], 2)

            junk = root / "junk.json"
            junk.write_text("{\"build\": ", encoding="utf-8")
            self.assertEqual(evaluate_files([str(junk)])[0], 2)

            empty = root / "empty.jsonl"
            empty.write_text("\n\n", encoding="utf-8")
            self.assertEqual(evaluate_files([str(empty)])[0], 2)

            base = root / "base.json"
            base.write_text(json.dumps(dict(run, build="base")), encoding="utf-8")
            current = root / "run.json"
            current.write_text(json.dumps(run), encoding="utf-8")
            self.assertEqual(evaluate_files([str(current), str(base)])[0], 0)
            self.assertEqual(evaluate_files([str(current), str(root / "absent.json")])[0], 2)
            self.assertEqual(evaluate_files([])[0], 2)


if __name__ == "__main__":
    unittest.main()
