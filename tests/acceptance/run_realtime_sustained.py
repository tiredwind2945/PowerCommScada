#!/usr/bin/env python3
"""Preserve bounded, paced component probes; overload is evidence, not acceptance."""

# Explicit test support paths; no production import depends on these modules.
import sys
from pathlib import Path
_test_root = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(_test_root / "tests/support"))
sys.path.insert(0, str(_test_root / "tests/acceptance"))
import argparse
from datetime import datetime, timezone
import json
import math
from pathlib import Path
import subprocess

from run_capacity_baseline import digest, host_metadata, run_case

ROOT = Path(__file__).resolve().parents[2]
SOURCES = (
    "server/realtime/src/PointPartitionStore.cpp",
    "server/realtime/include/powercommscada/realtime/PointPartitionStore.h",
    "server/realtime/include/powercommscada/realtime/PointValue.h",
    "tests/performance/realtime_sustained_benchmark.cpp",
    "tests/performance/CMakeLists.txt",
    "tests/acceptance/run_realtime_sustained.py",
)


def integer(value, name):
    if type(value) is not int or value < 0:
        raise ValueError(f"Missing or invalid nonnegative integer: {name}")
    return value


def options(arguments):
    if len(arguments) % 2 or len(set(arguments[::2])) != len(arguments) // 2:
        raise ValueError("Case arguments must be unique option/value pairs")
    return dict(zip(arguments[::2], arguments[1::2]))


def check_result(case, result):
    """Independently check rate accounting and distinguish an unmet load target."""
    if (result.get("schemaVersion") != 1
            or result.get("scope") != "component-sustained"
            or result.get("systemAcceptance") is not False
            or result.get("complete") is not True or result.get("validated") is not True):
        raise ValueError("Not complete, validated component evidence")
    arguments = options(case["args"])
    parameters = result["parameters"]
    parameter_names = {
        "--partitions": "partitions", "--points-per-partition": "pointsPerPartition",
        "--updates-per-batch": "updatesPerBatch", "--writers": "writers",
        "--readers": "readers", "--duration-ms": "durationMs",
        "--rate": "rate", "--peak-rate": "peakRate",
        "--peak-start-ms": "peakStartMs",
        "--peak-duration-ms": "peakDurationMs",
        "--backlog-batches": "backlogBatches",
        "--drain-ms": "drainMs", "--latency-budget-ms": "latencyBudgetMs",
    }
    for option, name in parameter_names.items():
        if option in arguments and parameters.get(name) != int(arguments[option]):
            raise ValueError(f"Measured parameter differs from requested {option}")
    duration = int(arguments["--duration-ms"])
    rate = int(arguments["--rate"])
    peak = int(arguments.get("--peak-rate", "0"))
    peak_duration = int(arguments.get("--peak-duration-ms", "0")) if peak else 0
    expected_offered = (rate * (duration - peak_duration) + peak * peak_duration) // 1000
    counts = {name: integer(result["updates"].get(name), name)
              for name in ("offered", "admitted", "applied", "rejected", "pending")}
    if counts["offered"] != expected_offered:
        raise ValueError("Offered load was reduced or differs from absolute rate schedule")
    if (counts["offered"] != counts["applied"] + counts["rejected"] + counts["pending"]
            or counts["admitted"] != counts["applied"] + counts["pending"]):
        raise ValueError("Update accounting does not conserve offered/admitted work")
    validation = result["validation"]
    total_points = int(arguments["--partitions"]) * int(arguments["--points-per-partition"])
    if (integer(validation.get("pointsChecked"), "pointsChecked") != total_points
            or integer(validation.get("uniquePointIds"), "uniquePointIds") != total_points):
        raise ValueError("Final validation did not cover every unique logical point")
    reads = integer(validation.get("concurrentReadChecks"), "concurrentReadChecks")
    retained = integer(validation.get("retainedSnapshotsChecked"), "retainedSnapshotsChecked")
    reader_rows = validation.get("readers")
    if not isinstance(reader_rows, list) or len(reader_rows) != int(arguments["--readers"]):
        raise ValueError("Missing evidence for each concurrent reader")
    active_readers = True
    for reader in reader_rows:
        evidence = [integer(reader.get(name), name) for name in (
            "concurrentReadChecks", "retainedSnapshotsChecked", "heldViewsOverlappingWrites")]
        active_readers = all(count > 0 for count in evidence) and active_readers
    if (sum(row["concurrentReadChecks"] for row in reader_rows) != reads
            or sum(row["retainedSnapshotsChecked"] for row in reader_rows) != retained):
        raise ValueError("Reader totals do not match per-reader evidence")
    if integer(result["latency"]["scheduledToApplied"].get("samples"), "latencySamples") != counts["applied"]:
        raise ValueError("Latency evidence does not cover all applied updates")
    apply_batches = integer(result["latency"]["applyBatch"].get("samples"), "applyBatch.samples")
    assembly_batches = integer(result["latency"]["batchEarliestPointAssemblyWait"].get("samples"), "assembly.samples")
    if assembly_batches != apply_batches or (counts["applied"] > 0 and apply_batches == 0):
        raise ValueError("Batch assembly wait evidence is missing for applied batches")
    steady = integer(result["updates"].get("steadyApplied"), "steadyApplied")
    drained = integer(result["updates"].get("drainApplied"), "drainApplied")
    if (steady + drained != counts["applied"] or result["updates"].get("steadyDurationMs") != duration):
        raise ValueError("Steady and drain measurements do not conserve applied work")
    windows = result.get("windows")
    if not isinstance(windows, list) or not windows:
        raise ValueError("Missing per-window offered/completion evidence")
    for name in ("offered", "applied", "rejected"):
        total = sum(integer(window.get(name), f"window.{name}") for window in windows)
        if total != counts[name]:
            raise ValueError(f"Window totals do not conserve {name}")
    latency = result["latency"]["scheduledToApplied"]["p99Microseconds"]
    if type(latency) not in (int, float) or not math.isfinite(latency) or latency < 0:
        raise ValueError("Invalid scheduled-to-applied latency")
    drain = result["updates"].get("actualDrainMs")
    if type(drain) not in (int, float) or not math.isfinite(drain) or drain < 0:
        raise ValueError("Missing or invalid actual drain duration")
    met = (counts["rejected"] == 0 and counts["pending"] == 0 and active_readers
           and latency <= int(arguments.get("--latency-budget-ms", "20")) * 1000
           and drain <= int(arguments["--drain-ms"]))
    if type(result.get("capacityTargetMet")) is not bool or result["capacityTargetMet"] != met:
        raise ValueError("Component capacity gate disagrees with independent evidence")
    return {"accountingConserved": True, "offeredRateMatchesPlan": True, "windowTotalsConserved": True,
            "allPointsChecked": True, "concurrentReadChecks": reads,
            "retainedSnapshotsChecked": retained, "componentTargetMet": met,
            "systemAcceptance": False}


def run(args):
    matrix_path = args.matrix.resolve()
    matrix = json.loads(matrix_path.read_text())
    if (matrix.get("schemaVersion") != 1 or matrix.get("scope") != "component-sustained"
            or matrix.get("systemAcceptance") is not False):
        raise ValueError("Unsupported sustained component matrix")
    cases = [case for case in matrix["cases"] if not args.case or case["id"] in args.case]
    if (not cases or len({case["id"] for case in matrix["cases"]}) != len(matrix["cases"])
            or (args.case and set(args.case) - {case["id"] for case in cases})):
        raise ValueError("Unknown, duplicate or empty case selection")
    binary_dir = args.binary_dir.resolve()
    binary = binary_dir / "powercommscada-realtime-sustained-benchmark"
    if not binary.is_file():
        raise ValueError("Build the sustained component benchmark first")
    cache = next((path for path in (binary_dir / "CMakeCache.txt",
                                   binary_dir.parent.parent / "CMakeCache.txt") if path.is_file()), None)
    build = [line for line in cache.read_text().splitlines() if line.startswith((
        "CMAKE_BUILD_TYPE:", "CMAKE_CXX_COMPILER:", "CMAKE_CXX_FLAGS_RELEASE:", "Qt6Core_DIR:"))] if cache else []
    if "CMAKE_BUILD_TYPE:STRING=Release" not in build:
        raise ValueError("Use an explicit Release build")
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=False)
    report_path = output / "result.json"
    report = {"schemaVersion": 1, "scope": "component-sustained", "complete": False,
              "systemAcceptance": False, "startedAt": datetime.now(timezone.utc).isoformat(),
              "matrix": matrix, "matrixSha256": digest(matrix_path), "build": build,
              "binarySha256": digest(binary), "sourceSha256": {name: digest(ROOT / name) for name in SOURCES},
              "gitHead": subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=ROOT, text=True).strip(),
              "hostBefore": host_metadata(), "testEnvironment": {"QT_HASH_SEED": "0"},
              "measurements": []}
    try:
        for repetition in range(args.repetitions):
            for case in cases:
                name = f"{case['id']}-{repetition + 1}"
                print(name, flush=True)
                measurement = run_case(binary, case["args"], output / name, args.timeout)
                # Keep raw evidence even if the stronger conservation check fails.
                row = {"case": case["id"], "repetition": repetition + 1, **measurement}
                report["measurements"].append(row)
                row["independentChecks"] = check_result(case, measurement["result"])
                report_path.write_text(json.dumps(report, ensure_ascii=False, indent=2) + "\n")
        report["complete"] = True
        report["allComponentTargetsMet"] = all(
            row["independentChecks"]["componentTargetMet"] for row in report["measurements"])
    except (OSError, ValueError, KeyError, TypeError, RuntimeError, subprocess.SubprocessError) as error:
        report["error"] = {"type": type(error).__name__, "message": str(error)}
        raise
    finally:
        report["hostAfter"] = host_metadata()
        report["finishedAt"] = datetime.now(timezone.utc).isoformat()
        report_path.write_text(json.dumps(report, ensure_ascii=False, indent=2) + "\n")
    print(report_path, flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary-dir", type=Path, required=True)
    parser.add_argument("--matrix", type=Path, default=ROOT / "tests/performance/realtime-sustained-matrix.json")
    parser.add_argument("--output", type=Path, required=True, help="Fresh evidence directory")
    parser.add_argument("--case", action="append")
    parser.add_argument("--repetitions", type=int, choices=range(1, 4), default=1)
    parser.add_argument("--timeout", type=int, default=90, metavar="SECONDS", help="Per-case timeout, 1..3700 seconds")
    try:
        args = parser.parse_args()
        if not 1 <= args.timeout <= 3700:
            parser.error("--timeout must be 1..3700 seconds")
        run(args)
    except (OSError, ValueError, KeyError, TypeError, RuntimeError, subprocess.SubprocessError) as error:
        parser.exit(1, f"Sustained component probe failed: {error}\n")


if __name__ == "__main__":
    main()
