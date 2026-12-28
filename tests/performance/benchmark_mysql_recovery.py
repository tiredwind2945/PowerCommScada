#!/usr/bin/env python3
"""Run ordered auxiliary comparisons, each with a fresh disposable MySQL.

Example: python3 tests/performance/benchmark_mysql_recovery.py --build-dir .build/release
  --browser /usr/bin/google-chrome --output .build/recovery-trials --profiles stock redo stock capacity

Exit 0 if all runs passed, 1 for workload failures, 2 for incomplete comparisons.
"""
import argparse
import csv
from datetime import datetime, timezone
import hashlib
import json
import os
from pathlib import Path
import signal
import subprocess
import sys

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(HERE.parent / "acceptance"))
import run_minimal_loop as runner
from summarize_auxiliary_recovery import interval, summarize


def now():
    return datetime.now(timezone.utc).isoformat(timespec="milliseconds")


def save(path, value):
    temporary = path.with_suffix(".tmp")
    temporary.write_text(json.dumps(value, indent=2, ensure_ascii=False, allow_nan=False) + "\n")
    temporary.replace(path)


def sha256(path):
    if not path.is_file() or not os.access(path, os.X_OK):
        raise RuntimeError(f"Missing executable: {path}")
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(block)
    return digest.hexdigest()


def run_trial(folder, build, browser, programs, profile, mode, diagnostics, pressure_probe=False):
    # Keep Qt and Playwright dependency paths, discard inherited scenario,
    # installation, logging and database overrides.
    env = {k: v for k, v in os.environ.items() if not k.startswith(("POWERCOMM", "MYSQL"))
           and k not in ("QT_LOGGING_RULES", "QT_MESSAGE_PATTERN", "NODE_OPTIONS", "PYTHONPATH")}
    env.update(POWERCOMM_TEST_SCADA_EXECUTABLE=str(programs["scada"]),
               POWERCOMM_TEST_FORWARD_EXECUTABLE=str(programs["forward"]),
               POWERCOMM_TEST_CLEANUP_EVIDENCE=str(folder / "cleanup.json"),
               MYSQL_TEST_LOGIN_FILE=str(folder / "no-login-file"))
    if diagnostics:
        categories = ("powercommscada.recovery.dispatchTiming", "powercommscada.recovery.inputTiming",
                      "powercommscada.recovery.inboxTiming", "powercomm.forward.observationTiming",
                      "powercommscada.alarm.pipelineTiming", "powercommscada.history.calculationTiming",
                      "powercommscada.realtime.pointSetTiming")
        env["QT_LOGGING_RULES"] = ";".join(name + ".debug=true" for name in categories)
    options = ["--mysql-capacity-profile"] if profile == "capacity" else ["--mysql-recovery-profile", profile]
    if pressure_probe:
        options.append("--auxiliary-pressure-probe")
    command = [sys.executable, runner.__file__, "--only-browser", "--browser", str(browser),
               "--build-dir", str(build), "--auxiliary-mixed", mode,
               "--auxiliary-mixed-evidence", str(folder / "auxiliary.json"), *options]
    # Let only the runner interrupt its own Node session and stop MySQL.
    # Otherwise a terminal interrupt may also kill mysqld during cleanup.
    with (folder / "log").open("x") as log, subprocess.Popen(
            command, env=env, stdout=log, stderr=subprocess.STDOUT, start_new_session=True) as child:
        def terminate(*_):
            raise KeyboardInterrupt

        previous = signal.signal(signal.SIGTERM, terminate)
        try:
            return child.wait()
        except KeyboardInterrupt:
            child.send_signal(signal.SIGINT)
            child.wait()
            raise
        finally:
            signal.signal(signal.SIGTERM, previous)


def cleanup_status(folder):
    result = {}
    for name, fields in (("cleanup.json", ("mysqlStopped", "ephemeralDataAndSecretsDeleted")),
                         ("auxiliary.json.runtime-cleanup.json", ("browserClosed", "fixtureStopped",
                                                                "fixtureExitedNormally", "fixtureFilesDeleted"))):
        try:
            receipt = json.loads((folder / name).read_text())
        except (OSError, ValueError):
            result[name] = None
            continue
        result[name] = (isinstance(receipt, dict) and receipt.get("schemaVersion") == 1
                        and all(receipt.get(key) is True for key in (*fields, "cleanupCompleted")))
        if name != "cleanup.json":
            result["uninterrupted"] = isinstance(receipt, dict) and receipt.get("interrupted") is False
    return result


def record_metrics(row, evidence, stats):
    online = stats["measurements"].get("online", {})
    recovery = stats["measurements"].get("recovery", {})
    live = (evidence.get("liveRecoveryEnd") or {}).get("runtime")
    failure = evidence.get("failureRuntime") or {}
    last = live or failure
    row["lastPendingPhase"] = "liveEnd" if live else "failure" if failure else None
    row["lastPendingSpan"] = (last.get("observations") or {}).get("pendingSequenceSpan")
    source = evidence.get("source") or failure.get("source") or {}
    row["sourcePhase"] = "stopped" if evidence.get("source") else "failure" if source else None
    row.update(mysqlConfiguration=stats["mysqlConfiguration"], lastPhase=stats["lastPhase"],
               recoveryTiming=stats["recoveryTiming"], liveCatchupMilliseconds=stats["liveCatchupMilliseconds"],
               onlineWindow=interval(online.get("timeline", [])),
               mysqlBeforeRestart=recovery.get("mysqlBeforeRestart", {}), recoveryWindows=recovery.get("windows", {}),
               sourceCompleted=source.get("completed"),
               rawCount=evidence.get("rawConservation", {}).get("count"),
               calculatedAlarms=stats["calculatedAlarms"])


def collect(folder, row, targets):
    path = folder / "auxiliary.json"
    evidence = json.loads(path.read_text())
    stats = summarize(path)
    save(folder / "stats.json", stats)
    record_metrics(row, evidence, stats)
    mode = row["mode"]
    if (evidence.get("schemaVersion") != 1 or evidence.get("mode") != mode
            or evidence.get("mysqlProfile") != row["profile"] or not evidence.get("finishedAt")
            or not row["mysqlConfiguration"].get("version") or evidence.get("targets") != targets
            or evidence.get("profile") != targets["modes"][mode]):
        raise RuntimeError("Incomplete or mismatched mixed workload evidence")
    row["cleanup"] = cleanup_status(folder)
    if not all(row["cleanup"].values()):
        raise RuntimeError("Missing cleanup evidence, incomplete cleanup or interrupted run")
    if row["exitCode"] == 0:
        runner.validate_auxiliary_mixed_evidence(path, mode, targets)
        row["conserved"] = row["rawCount"]
        return "passed"
    if (row["exitCode"] == 1 and evidence.get("complete") is False
            and evidence.get("failure") and evidence.get("windows")):
        return "failed"
    raise RuntimeError("Unexpected acceptance runner exit or missing failure evidence")


def comparison(row):
    """Flatten paired intervals without combining pre- and post-recovery samples."""
    timing = row.get("recoveryTiming", {})
    clients = (timing.get("clients") or []) + [None, None]
    first = timing.get("firstCurrentBacklog") or {}
    both = timing.get("bothCurrentBacklog") or {}
    online = row.get("onlineWindow") or {}
    windows = row.get("recoveryWindows", {})
    window = windows.get("observed") or {}
    late = windows.get("after30Seconds") or {}
    alarms = row.get("calculatedAlarms", {})
    return {
        "run": row["directory"], "status": row["status"], "lastPhase": row.get("lastPhase"),
        "mode": row.get("mode"), "diagnostics": row.get("diagnostics"),
        "calculatedAlarmMaxRejected": alarms.get("maxRejected"), "calculatedAlarmMaxFailed": alarms.get("maxFailed"),
        "firstCurrentMs": timing.get("firstCurrentMilliseconds"),
        "firstSampledMs": first.get("sampledMilliseconds"), "firstPending": first.get("pendingSequenceSpan"),
        "firstOfflineRemaining": first.get("offlineRemaining"),
        "clientAMs": (clients[0] or {}).get("currentMilliseconds"),
        "clientBMs": (clients[1] or {}).get("currentMilliseconds"),
        "bothCurrentMs": timing.get("bothCurrentMilliseconds"), "targetMet": timing.get("targetMet"),
        "bothSampledMs": both.get("sampledMilliseconds"), "bothPending": both.get("pendingSequenceSpan"),
        "bothOfflineRemaining": both.get("offlineRemaining"),
        "businessBoundaryObservedMs": timing.get("businessBoundaryObservedMilliseconds"),
        "catchupMs": row.get("liveCatchupMilliseconds"), "completeMs": timing.get("completedMilliseconds"),
        "lastPendingSpan": row.get("lastPendingSpan"), "lastPendingPhase": row.get("lastPendingPhase"),
        "sourceCompleted": row.get("sourceCompleted"), "sourcePhase": row.get("sourcePhase"),
        "rawCount": row.get("rawCount"), "conserved": row.get("conserved"),
        "onlineBufferPoolWaits": online.get("bufferPoolWaitsDelta"),
        "onlineMaxDirtyPercent": online.get("dirtyPercent", {}).get("max"),
        "onlineRowLockWaits": online.get("rowLockWaitsDelta"), "onlineRowLockMs": online.get("rowLockMillisecondsDelta"),
        "beforeRestartRedoAgeBytes": row.get("mysqlBeforeRestart", {}).get("redoAgeBytes"),
        "observedFromMs": window.get("fromMilliseconds"), "observedToMs": window.get("toMilliseconds"),
        "sourcePerSecond": window.get("sourceCompletedPerSecond"), "centerPerSecond": window.get("centerNextPerSecond"),
        "pagesFlushedPerSecond": window.get("pagesFlushedPerSecond"),
        "maxRedoAgeBytes": window.get("redoAgeBytes", {}).get("max"),
        "maxDirtyPercent": window.get("dirtyPercent", {}).get("max"),
        "bufferPoolWaits": window.get("bufferPoolWaitsDelta"), "logWaits": window.get("logWaitsDelta"),
        "rowLockWaits": window.get("rowLockWaitsDelta"), "rowLockMs": window.get("rowLockMillisecondsDelta"),
        "checkpointCapacities": window.get("checkpointProgressInRedoCapacities"),
        "dataFileMeanWriteUs": window.get("dataFileMeanWriteUs"), "redoFileMeanWriteUs": window.get("redoFileMeanWriteUs"),
        "after30sFromMs": late.get("fromMilliseconds"), "after30sToMs": late.get("toMilliseconds"),
        "after30sSourcePerSecond": late.get("sourceCompletedPerSecond"),
        "after30sCenterPerSecond": late.get("centerNextPerSecond"),
        "after30sPagesFlushedPerSecond": late.get("pagesFlushedPerSecond"),
    }


def save_index(output, index):
    """Keep a flat comparison alongside the detailed evidence, including failures."""
    save(output / "index.json", index)
    with (output / "comparison.tmp").open("w", newline="") as handle:
        rows = [comparison(row) for row in index["runs"]]
        writer = csv.DictWriter(handle, fieldnames=list(rows[0]))
        writer.writeheader()
        writer.writerows(rows)
    (output / "comparison.tmp").replace(output / "comparison.csv")


def benchmark(args):
    probe = getattr(args, "pressure_probe", False)
    if probe and (args.mode != "smoke" or set(args.profiles) != {"managed"} or not args.diagnostics):
        raise RuntimeError("Pressure probe requires --mode smoke --profiles managed --diagnostics")
    build, browser = args.build_dir.resolve(strict=True), args.browser.resolve(strict=True)
    if not browser.is_file() or not os.access(browser, os.X_OK):
        raise RuntimeError(f"Missing browser executable: {browser}")
    programs = {"scada": build / "server/app/powercommscada-server",
                "forward": build / "server/forward/powercomm-forwarderd",
                "fixture": build / "tests/integration/powercommscada_minimal_loop_fixture"}
    targets = json.loads((HERE / "auxiliary-mixed-targets.json").read_text())

    def fingerprints():
        return {name: sha256(path) for name, path in programs.items()}

    hashes = fingerprints()
    args.output.mkdir(mode=0o700, parents=True, exist_ok=False)
    output = args.output.resolve()
    index = {"schemaVersion": 1, "buildDir": str(build), "browser": str(browser),
             "sha256": hashes, "profiles": args.profiles, "startedAt": now(), "runs": [], "status": "running"}
    for number, profile in enumerate(args.profiles, 1):
        folder = output / f"{number:02d}-{profile}"
        row = {"profile": profile, "directory": folder.name, "startedAt": now(), "status": "running",
               "mode": args.mode, "diagnostics": args.diagnostics, "pressureProbe": probe}
        index["runs"].append(row)
        save_index(output, index)
        print(f"{folder.name} started", flush=True)
        try:
            folder.mkdir(mode=0o700)
            if hashes != fingerprints():
                raise RuntimeError("Build changed before trial")
            row["exitCode"] = run_trial(folder, build, browser, programs, profile, args.mode, args.diagnostics, probe)
            row["sha256"] = fingerprints()
            if row["sha256"] != hashes:
                raise RuntimeError("Build changed during trial")
            row["status"] = collect(folder, row, targets)
        except KeyboardInterrupt:
            row["status"] = index["status"] = "interrupted"
            row["cleanup"] = cleanup_status(folder)
            return 130
        except (OSError, RuntimeError, ValueError, KeyError, TypeError, AttributeError) as error:
            row["status"] = index["status"] = "stopped"
            row["error"] = str(error)
            print(error, file=sys.stderr)
            return 2
        finally:
            row["finishedAt"] = now()
            if index["status"] != "running":
                index["finishedAt"] = row["finishedAt"]
            save_index(output, index)
            print(folder.name, row["status"], flush=True)
    passed = all(row["status"] == "passed" for row in index["runs"])
    index.update(status="passed" if passed else "failed", finishedAt=now())
    save_index(output, index)
    return 0 if passed else 1


if __name__ == "__main__":
    os.umask(0o077)
    parser = argparse.ArgumentParser(description=__doc__)
    for option in ("--build-dir", "--browser", "--output"):
        parser.add_argument(option, type=Path, required=True)
    parser.add_argument("--profiles", nargs="+", choices=(*runner.MYSQL_RECOVERY_PROFILES, "capacity"),
                        default=["stock", "redo", "io", "buffer", "managed"], help="In order, repeats allowed")
    parser.add_argument("--mode", choices=("smoke", "qualified"), default="smoke")
    parser.add_argument("--diagnostics", action="store_true", help="Enable detailed timings, outside acceptance")
    parser.add_argument("--pressure-probe", action="store_true", help="Briefly block session renewal, the retention guard and alarm rules during disposable managed smoke diagnostics")
    try:
        sys.exit(benchmark(parser.parse_args()))
    except (OSError, RuntimeError) as error:
        parser.exit(2, f"{error}\n")
