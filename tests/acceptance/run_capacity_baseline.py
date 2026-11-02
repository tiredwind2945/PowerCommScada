#!/usr/bin/env python3
"""Run bounded, sequential component capacity cases and preserve raw evidence."""
import argparse
from datetime import datetime, timezone
import hashlib
import json
import os
from pathlib import Path
import platform
import signal
import shutil
import subprocess
import time

ROOT = Path(__file__).resolve().parents[2]
SOURCES = (
    "server/realtime/src/PointPartitionStore.cpp",
    "server/history/src/HistoryTrendReducer.cpp",
    "server/persistence/adapters/mysql/src/repositories/MySqlHistorySampleRepository.cpp",
)
HARNESS_SOURCES = (
    "tests/performance/realtime_benchmark.cpp", "tests/performance/trend_benchmark.cpp",
    "tests/performance/history_mysql_benchmark.cpp", "tests/performance/CMakeLists.txt",
    "tests/acceptance/run_capacity_baseline.py", "tests/acceptance/run_capacity_mysql.py",
    "server/realtime/include/powercommscada/realtime/PointPartitionStore.h",
    "server/realtime/include/powercommscada/realtime/PointValue.h",
    "server/history/include/powercommscada/history/HistoryTrendReducer.h",
    "server/history/include/powercommscada/history/HistorySample.h",
)
BINARIES = {"realtime": "powercommscada-realtime-benchmark",
            "trend": "powercommscada-trend-benchmark"}


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def host_metadata():
    cpu = None
    if Path("/proc/cpuinfo").exists():
        cpu = next((line.partition(":")[2].strip() for line in
                    Path("/proc/cpuinfo").read_text().splitlines()
                    if line.startswith("model name")), None)
    return {"platform": platform.platform(), "machine": platform.machine(),
            "cpuModel": cpu, "logicalCpuCount": os.cpu_count(),
            "loadAverage": list(os.getloadavg()) if hasattr(os, "getloadavg") else None,
            "meminfo": Path("/proc/meminfo").read_text() if Path("/proc/meminfo").exists() else None,
            "diskFreeBytes": shutil.disk_usage(ROOT).free}


def run_case(binary, args, prefix, timeout):
    # Qt/application startup allocations depend on executable-path length.
    # Use the same actual path (not a symlink resolved back to a variant) for
    # both variants, so allocator/trim behavior is not an argv/path artifact.
    launch = prefix.parent / ("benchmark-under-test.exe" if os.name == "nt" else "benchmark-under-test")
    shutil.copy2(binary, launch)
    command = [str(launch), *args]
    metrics_path = prefix.with_suffix(".resources.json")
    # GNU time reports this child's own maximum RSS, unlike cumulative
    # RUSAGE_CHILDREN, whose high-water mark contaminates later cases.
    if platform.system() == "Linux" and Path("/usr/bin/time").is_file():
        command = ["/usr/bin/time", "-o", str(metrics_path), "-f",
                   '{"maxRssKiB":%M,"userSeconds":%U,"systemSeconds":%S,"elapsedSeconds":%e}',
                   *command]
    started = time.monotonic()
    env = os.environ.copy()
    env["QT_HASH_SEED"] = "0"  # Identical test layout, never a product default.
    process = subprocess.Popen(command, text=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                               env=env, start_new_session=os.name == "posix")
    try:
        stdout, stderr = process.communicate(timeout=timeout)
    except subprocess.TimeoutExpired:
        # Kill the GNU-time wrapper and its child together; no orphan load.
        if os.name == "posix":
            os.killpg(process.pid, signal.SIGKILL)
        else:
            process.kill()
        stdout, stderr = process.communicate()
        prefix.with_suffix(".stdout.json").write_text(stdout)
        prefix.with_suffix(".stderr.log").write_text(stderr)
        raise RuntimeError(f"{binary.name} timed out; partial evidence: {prefix}")
    prefix.with_suffix(".stdout.json").write_text(stdout)
    prefix.with_suffix(".stderr.log").write_text(stderr)
    if process.returncode:
        raise RuntimeError(f"{binary.name} failed ({process.returncode}); see {prefix}")
    result = json.loads(stdout)
    if result.get("validated") is not True or result.get("complete") is not True:
        raise RuntimeError(f"Benchmark did not validate its result: {prefix}")
    metrics = json.loads(metrics_path.read_text()) if metrics_path.exists() else None
    return {"result": result, "resources": metrics,
            "wallSeconds": time.monotonic() - started}


def semantic_comparison(case, rows):
    hashes = {row["result"]["outputSha256"] for row in rows
              if "outputSha256" in row["result"]}
    if hashes and any(not isinstance(row["result"].get("outputSha256"), str)
        or len(row["result"]["outputSha256"]) != 64
        or any(c not in "0123456789abcdef" for c in row["result"]["outputSha256"])
        for row in rows):
        raise RuntimeError(f"Missing or invalid semantic output hash: {case['id']}")
    if case["component"] == "trend":
        if not hashes:
            raise RuntimeError(f"Trend semantic output hash missing: {case['id']}")
        outcomes = {(row["result"].get("outcome"), row["result"].get("expectedOutcome"),
                     row["result"].get("reductionSucceeded")) for row in rows}
        if len(outcomes) != 1 or any(actual not in ("reduced", "insufficient_budget")
            or actual != expected or succeeded is not (actual == "reduced")
            for actual, expected, succeeded in outcomes):
            raise RuntimeError(f"Trend outcome differs or is missing: {case['id']}")
    if len(hashes) > 1:
        raise RuntimeError(f"Baseline/candidate semantic output differs: {case['id']}")
    return {"case": case["id"], "outputSha256Equal": True if hashes else None,
            "independentSemanticChecksPassed": True}


def run(args):
    matrix_path = args.matrix.resolve()
    matrix = json.loads(matrix_path.read_text())
    if matrix.get("schemaVersion") != 1 or matrix.get("scope") != "component":
        raise ValueError("Unsupported capacity matrix")
    cases = [case for case in matrix["cases"] if not args.case or case["id"] in args.case]
    if not cases or (args.case and set(args.case) - {case["id"] for case in cases}):
        raise ValueError("Unknown or empty case selection")
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=False)
    build_dir = args.binary_dir.resolve()
    variants = ["baseline", "candidate"] if args.compare_baseline else ["candidate"]
    binaries = {}
    for component in {case["component"] for case in cases}:
        for variant in variants:
            binary = build_dir / (BINARIES[component] + ("-baseline" if variant == "baseline" else ""))
            if not binary.is_file():
                raise ValueError(f"Build benchmark first: {binary}")
            binaries[(component, variant)] = binary
    cache = next((p for p in (build_dir / "CMakeCache.txt", build_dir.parent.parent / "CMakeCache.txt")
                  if p.is_file()), None)
    cache_lines = cache.read_text().splitlines() if cache else []
    build = [line for line in cache_lines if line.startswith((
        "CMAKE_BUILD_TYPE:", "CMAKE_CXX_COMPILER:", "CMAKE_CXX_FLAGS_RELEASE:", "Qt6Core_DIR:"))]
    if not args.allow_debug and "CMAKE_BUILD_TYPE:STRING=Release" not in build:
        raise ValueError("Use a Release build, or explicitly pass --allow-debug for functional smoke only")
    git = subprocess.run(["git", "rev-parse", "HEAD"], cwd=ROOT, text=True, capture_output=True, check=True)
    report = {"schemaVersion": 1, "complete": False,
              "startedAt": datetime.now(timezone.utc).isoformat(),
              "scope": "component", "systemAcceptance": False,
              "matrixSha256": digest(matrix_path), "matrix": matrix,
              "gitHead": git.stdout.strip(), "build": build,
              "sourceSha256": {path: digest(ROOT / path) for path in SOURCES},
              "harnessSha256": {path: digest(ROOT / path) for path in HARNESS_SOURCES},
              "testEnvironment": {"QT_HASH_SEED": "0"},
              "invocation": "Both variants copied sequentially to the same executable path",
              "binarySha256": {f"{key[0]}:{key[1]}": digest(path) for key, path in binaries.items()},
              "hostBefore": host_metadata(), "measurements": []}
    if args.baseline_source_dir:
        report["baselineSourceSha256"] = {
            path: digest(args.baseline_source_dir.resolve() / path) for path in SOURCES}
    report_path = output / "result.json"
    try:
        for repetition in range(args.repetitions):
            for case in cases:
                # Alternate order to reduce consistent warm-cache/order bias.
                order = variants if repetition % 2 == 0 else list(reversed(variants))
                for variant in order:
                    name = f"{case['id']}-{variant}-{repetition + 1}"
                    print(name, flush=True)
                    measurement = run_case(binaries[(case["component"], variant)],
                                           case["args"], output / name, args.timeout)
                    report["measurements"].append({"case": case["id"], "variant": variant,
                                                   "repetition": repetition + 1, **measurement})
                    report_path.write_text(json.dumps(report, ensure_ascii=False, indent=2) + "\n")
        comparisons = []
        if args.compare_baseline:
            for case in cases:
                rows = [row for row in report["measurements"] if row["case"] == case["id"]]
                comparisons.append(semantic_comparison(case, rows))
        report["semanticComparisons"] = comparisons
        report["complete"] = True
    finally:
        report["hostAfter"] = host_metadata()
        report["finishedAt"] = datetime.now(timezone.utc).isoformat()
        report_path.write_text(json.dumps(report, ensure_ascii=False, indent=2) + "\n")
    print(report_path, flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary-dir", type=Path, required=True,
                        help="Release tests/performance directory")
    parser.add_argument("--matrix", type=Path, default=ROOT / "tests/performance/capacity-matrix.json")
    parser.add_argument("--output", type=Path, required=True, help="Fresh evidence directory")
    parser.add_argument("--compare-baseline", action="store_true")
    parser.add_argument("--baseline-source-dir", type=Path)
    parser.add_argument("--case", action="append")
    parser.add_argument("--repetitions", type=int, choices=range(1, 11), default=3)
    parser.add_argument("--timeout", type=int, choices=range(1, 301), default=60)
    parser.add_argument("--allow-debug", action="store_true")
    try:
        run(parser.parse_args())
    except (OSError, ValueError, RuntimeError, subprocess.SubprocessError) as error:
        parser.exit(1, f"Capacity baseline failed: {error}\n")


if __name__ == "__main__":
    main()
