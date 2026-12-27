"""Compare matching JSON measurements or examine recording_soak.ps1 JSONL.
Single-run JSON keys: build, hardware, workload, metrics (units below).
CPU is compared in percent of one logical core. Declare idleCpuUnit,
logicalProcessors and elapsedSeconds. GPU uses whole-machine percent. Frame delta uses paired
game-only vs recording p95, save measures request to acknowledgement.
Recording JSONL header keys: build, hardware, workload, hours (8-24), gap in
seconds (10-300), then samples with seconds, rotation and the growth metrics.
Exit 0 = pass, 1 = regression, 2 = incomplete or incompatible evidence.
"""
import json
from pathlib import Path
import statistics
import sys

# Initial engineering targets. Absolute noise floors also apply to comparisons.
TARGETS = {"idleCpuCorePct": (1, .2), "idleMiB": (300, 16), "gpuDeltaPct": (5, 1),
           "frameDeltaMs": (2, .5), "ackP95Ms": (100, 10), "gallerySaveMs": (150, 15)}
GROWTH = {"privateMiB": 64, "handles": 50, "threads": 4, "gpuMiB": 64}
TIMELINE = ("seconds", "rotation")


def valid(x):
    return type(x) in (float, int) and 0 <= x <= sys.float_info.max


def identified(record):
    if not isinstance(record, dict):
        return False
    def named(value):
        return isinstance(value, str) and bool(value.strip())
    hardware = record.get("hardware")
    return (named(record.get("build")) and named(record.get("workload"))
            and (named(hardware) or (isinstance(hardware, list)
                 and bool(hardware) and all(map(named, hardware)))))


def normalized_metrics(run):
    """Return a copy with idle CPU expressed as a percentage of one logical core."""
    data = run.get("metrics")
    cores = run.get("logicalProcessors")
    elapsed = run.get("elapsedSeconds")
    if not isinstance(data, dict) or type(cores) is not int or cores < 1:
        return None
    if not valid(elapsed) or not elapsed:
        return None
    unit = run.get("idleCpuUnit")
    if unit == "process-seconds":
        seconds = data.get("idleCpuSeconds")
        if not valid(seconds):
            return None
        value = seconds / elapsed * 100
    elif unit in ("machine-percent", "core-percent"):
        value = data.get("idleCpuPct")
        if not valid(value):
            return None
        if unit == "machine-percent":
            value *= cores
    else:
        return None
    if not valid(value) or value > 100 * cores:
        return None
    return dict(data, idleCpuCorePct=value)


def assess(run, baseline=None):
    if not identified(run):
        return 2, ["missing run identity"]
    if baseline is not None and (not identified(baseline) or any(
            run[k] != baseline.get(k) for k in ("hardware", "workload"))):
        return 2, ["incompatible runs"]
    metrics = normalized_metrics(run)
    old_metrics = normalized_metrics(baseline) if baseline is not None else {}
    if metrics is None or old_metrics is None:
        return 2, ["invalid metrics or missing idle CPU units, processor count or duration"]
    failures, missing = [], []
    for key, (limit, floor) in TARGETS.items():
        value = metrics.get(key)
        old = old_metrics.get(key) if baseline is not None else None
        if not valid(value) or (baseline is not None and not valid(old)):
            missing.append(key)
            continue
        if value > limit or (old is not None and value - old > max(floor, old * .2)):
            failures.append(key)
    return verdict(failures, missing)


def verdict(failures, missing):
    return (1 if failures else 2 if missing else 0), {"failed": failures, "missing": missing}


def endurance(meta, samples):
    if not identified(meta):
        return 2, ["missing recording identity"]
    hours, gap = meta.get("hours"), meta.get("gap")
    if not (valid(hours) and 8 <= hours <= 24) or not (valid(gap) and 10 <= gap <= 300):
        return 2, ["invalid recording range"]
    if not isinstance(samples, list) or not samples:
        return 2, ["short recording"]
    previous = rotation = 0
    stalled = False
    for index, s in enumerate(samples):
        if not isinstance(s, dict) or not all(valid(s.get(k)) for k in TIMELINE):
            return 2, ["invalid sample"]
        now = s["seconds"]
        if not rotation <= s["rotation"] <= now or (
                index > 0 and not previous < now <= previous + gap):
            return 2, ["invalid sample timeline"]
        rotation, previous = s["rotation"], now
        if now - rotation > gap:
            stalled = True
    if samples[0]["seconds"] > gap or samples[-1]["seconds"] < hours * 3600:
        return 2, ["short recording"]
    if any(not valid(s.get(key)) for s in samples for key in GROWTH):
        return 2, ["invalid growth sample"]
    if stalled:
        return 1, ["recording stalled"]
    failures, missing = [], []
    warm = [s for s in samples if s["seconds"] >= 300]
    for key, limit in GROWTH.items():
        start, end = [statistics.median(s[key] for s in group) for group in (warm[:60], warm[-60:])]
        if end - start > limit:
            failures.append(key)
    return verdict(failures, missing)


def evaluate_files(args):
    """Decode evidence paths into an exit code and report."""
    if len(args) < 1:
        return 2, ["missing evidence path"]
    try:
        text = Path(args[0]).read_text(encoding="utf-8-sig")
    except (OSError, UnicodeDecodeError):
        return 2, ["unreadable evidence"]
    lines = [line for line in text.splitlines() if line.strip()]
    if not lines:
        return 2, ["missing evidence"]
    try:
        header = json.loads(lines[0])
    except ValueError:
        header = None
    if isinstance(header, dict) and ("hours" in header or "gap" in header):
        samples = []
        for line in lines[1:]:
            try:
                samples.append(json.loads(line))
            except ValueError:
                return 2, ["truncated recording"]
        return endurance(header, samples)
    try:
        record = json.loads("\n".join(lines))
    except ValueError:
        return 2, ["invalid evidence"]
    baseline = None
    if len(args) > 1:
        try:
            baseline = json.loads(Path(args[1]).read_text(encoding="utf-8-sig"))
        except (OSError, UnicodeDecodeError, ValueError):
            return 2, ["invalid baseline evidence"]
    return assess(record, baseline)


if __name__ == "__main__":
    code, report = evaluate_files(sys.argv[1:])
    print(json.dumps(report))
    sys.exit(code)
