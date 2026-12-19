"""Compare matching JSON measurements or examine recording_soak.ps1 JSONL.
Single-run JSON keys: build, hardware, workload, metrics (units below).
CPU and GPU use percentage of the whole machine, frame delta uses paired
game-only vs recording p95, save measures request to acknowledgement.
Exit 0 = pass, 1 = regression, 2 = incomplete or incompatible evidence.
"""
import json
import math
from pathlib import Path
import statistics
import sys

# Initial engineering targets. Absolute noise floors also apply to comparisons.
TARGETS = {"idleCpuPct": (1, .2), "idleMiB": (300, 16), "gpuDeltaPct": (5, 1),
           "frameDeltaMs": (2, .5), "ackP95Ms": (100, 10), "gallerySaveMs": (150, 15)}
GROWTH = {"privateMiB": 64, "handles": 50, "threads": 4, "gpuMiB": 64}


def valid(x):
    return type(x) in (float, int) and math.isfinite(x) and x >= 0


def assess(run, baseline=None):
    if not all(run.get(k) for k in ("build", "hardware", "workload")):
        return 2, ["missing run identity"]
    if baseline is not None and (not baseline.get("build") or any(
            run[k] != baseline.get(k) for k in ("hardware", "workload"))):
        return 2, ["incompatible runs"]
    failures, missing = [], []
    for key, (limit, floor) in TARGETS.items():
        value = run.get("metrics", {}).get(key)
        old = baseline.get("metrics", {}).get(key) if baseline is not None else None
        if not valid(value) or (baseline is not None and not valid(old)):
            missing.append(key)
            continue
        if value > limit or (old is not None and value - old > max(floor, old * .2)):
            failures.append(key)
    return verdict(failures, missing)


def verdict(failures, missing):
    return (1 if failures else 2 if missing else 0), {"failed": failures, "missing": missing}


def endurance(meta, samples):
    if not samples or not 8 <= meta["hours"] <= 24 or samples[-1]["seconds"] < meta["hours"] * 3600:
        return 2, ["short recording"]
    failures, missing = [], []
    previous = rotation = 0
    for s in samples:
        now = s["seconds"]
        if not previous < now <= previous + meta["gap"] or not rotation <= s["rotation"] <= now:
            return 2, ["invalid sample timeline"]
        if now - rotation > meta["gap"]:
            return 1, ["recording stalled"]
        rotation, previous = s["rotation"], now
    warm = [s for s in samples if s["seconds"] >= 300]
    for key, limit in GROWTH.items():
        if not all(valid(s.get(key)) for s in warm):
            missing.append(key)
            continue
        start, end = [statistics.median(s[key] for s in group) for group in (warm[:60], warm[-60:])]
        if end - start > limit:
            failures.append(key)
    return verdict(failures, missing)


if __name__ == "__main__":
    lines = Path(sys.argv[1]).read_text(encoding="utf-8-sig").splitlines()
    try:
        current = json.loads(lines[0])
    except json.JSONDecodeError:
        current = None
    if current and "hours" in current:
        result = endurance(current, list(map(json.loads, lines[1:])))
    else:
        result = assess(json.loads("\n".join(lines)),
                        json.loads(Path(sys.argv[2]).read_text(encoding="utf-8-sig")) if len(sys.argv) > 2 else None)
    print(json.dumps(result[1]))
    sys.exit(result[0])
