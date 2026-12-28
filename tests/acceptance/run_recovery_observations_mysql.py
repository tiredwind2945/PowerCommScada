#!/usr/bin/env python3
"""Exercise raw recovery input transactions on disposable real MySQL 8.

Inject both COMMIT outcomes through a loopback-only packet proxy. The data
directory, database, accounts and process belong exclusively to this run.

For a separate managed-profile storage comparison, build the integration
target in each checkout and run this script twice.
  --append-benchmark --build-dir BUILD_A --output OUT_A
  --append-benchmark --build-dir BUILD_B --output OUT_B --compare-result OUT_A/result.json
The result describes one storage writer. Mixed-load acceptance runs separately.
"""

# Explicit test support paths; no production import depends on these modules.
import sys
from pathlib import Path
_test_root = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(_test_root / "tests/support"))
sys.path.insert(0, str(_test_root / "tests/acceptance"))
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import socket
import subprocess
import tempfile
import time

from mysql_commit_proxy import ScopeCommitProxy


def append_mysql_options():
    # Reuse the mixed scenario's managed options without starting a service,
    # Forward, a browser, or a capacity-profile database.
    from run_minimal_loop import mysql_profile_options
    return mysql_profile_options(argparse.Namespace(
        mysql_recovery_profile="managed", auxiliary_mixed=True, mysql_capacity_profile=False))


def append_mysql_settings(client, env, options):
    from run_minimal_loop import expected_mysql_settings
    expected = expected_mysql_settings(options)
    names = sorted(set(expected) | {"innodb_redo_log_capacity", "innodb_flush_method",
                                    "innodb_page_size", "innodb_io_capacity", "innodb_io_capacity_max"})
    query = "SHOW GLOBAL VARIABLES WHERE Variable_name IN (" + ",".join(f"'{key}'" for key in names) + ")"
    values = subprocess.check_output(client + ["--batch", "--skip-column-names", "-e", query],
                                     env=env, text=True, timeout=10)
    settings = dict(line.split("\t", 1) for line in values.splitlines())
    for name, value in expected.items():
        if settings.get(name) != value:
            raise RuntimeError(f"Unexpected managed MySQL setting {name}")
    return settings


def append_summary(proof):
    """Reject skips, incomplete rows, or incomparable window boundaries."""
    total, window_size = 327680, 32768
    if (proof["fixture"] != "raw-schema1-4080-v1" or proof["schemaVersion"] != 1
            or proof["groups"] != 160 or proof["groupRows"] != 2048
            or proof["storedCount"] != total or proof["nextSequence"] != total + 1
            or proof["rowVersion"] != 161 or proof["windowRows"] != window_size
            or len(proof["windows"]) != total // window_size
            or proof["sourceSha256"] != proof["verifiedSha256"]
            or not 755 * total <= proof["sourceBytes"] <= 775 * total):
        raise RuntimeError("Incomplete raw append benchmark evidence")
    for index, window in enumerate(proof["windows"]):
        if (window["firstSequence"] != index * window_size + 1
                or window["lastSequence"] != (index + 1) * window_size
                or window["sourceSha256"] != window["verifiedSha256"]
                or window["elapsedNs"] <= 0 or window["storedBytes"] <= 0):
            raise RuntimeError("Invalid raw append window")
        window["recordsPerSecond"] = round(window_size * 1e9 / window["elapsedNs"], 2)
    for field in ("sourceBytes", "storedBytes"):
        if sum(item[field] for item in proof["windows"]) != proof[field]:
            raise RuntimeError("Raw append byte count mismatch")
    for name in ("Innodb_os_log_written", "Innodb_buffer_pool_pages_flushed",
                 "Innodb_buffer_pool_wait_free", "Innodb_log_waits", "Innodb_data_written"):
        if sum(item["mysqlDelta"][name] for item in proof["windows"]) != proof["mysqlDelta"][name]:
            raise RuntimeError(f"Raw append counter mismatch for {name}")
    # Wall time includes ten status probes. Each window times only the 16
    # consecutive writes and their receipt checks, excluding those probes.
    proof["recordsPerSecond"] = round(total * 1e9 / proof["appendElapsedNs"], 2)
    proof["sourceBytesPerRecord"] = round(proof["sourceBytes"] / total, 2)
    proof["storedBytesPerRecord"] = round(proof["storedBytes"] / total, 2)
    proof["redoBytesPerRecord"] = round(proof["mysqlDelta"]["Innodb_os_log_written"] / total, 2)
    return proof


def append_comparison(baseline, current):
    if (not baseline.get("complete") or not baseline.get("cleanupCompleted")
            or any(baseline.get(key) != current[key] for key in ("mysqlVersion", "mysqlSettings", "scope"))):
        raise RuntimeError("Baseline requires a completed benchmark with identical MySQL settings")
    old, new = append_summary(baseline["appendBenchmark"]), current["appendBenchmark"]
    if (old["sourceSha256"] != new["sourceSha256"] or old["sourceBytes"] != new["sourceBytes"]
            or [w["sourceSha256"] for w in old["windows"]] != [w["sourceSha256"] for w in new["windows"]]):
        raise RuntimeError("Baseline uses different input bytes or order")
    return {
        "baselineBinarySha256": baseline["binarySha256"],
        "sameSourceSha256": True,
        "speedup": round(old["appendElapsedNs"] / new["appendElapsedNs"], 4),
        "storedBytesDelta": new["storedBytes"] - old["storedBytes"],
        "mysqlDeltaDifference": {key: new["mysqlDelta"][key] - value for key, value in old["mysqlDelta"].items()},
        "windowSpeedup": [round(a["elapsedNs"] / b["elapsedNs"], 4)
                          for a, b in zip(old["windows"], new["windows"])],
    }


def run(args):
    executable = Path(args.build_dir).resolve() / "tests/integration/powercommscada_integration_mysql_recovery_observations"
    if not executable.is_file():
        raise RuntimeError("Build powercommscada_integration_mysql_recovery_observations first")
    output = Path(args.output).resolve()
    output.mkdir(parents=True, exist_ok=True)
    mysql_options = append_mysql_options() if args.append_benchmark else []
    if args.append_benchmark and any((output / name).exists() for name in ("benchmark.json", "result.json")):
        raise RuntimeError("Use a fresh directory for each append benchmark")
    env = dict(os.environ)
    for key in ("MYSQL_PWD", "MYSQL_HOME", "POWERCOMMSCADA_TEST_MYSQL_PASSWORD",
                "POWERCOMMSCADA_TEST_OBSERVATION_PROXY_PORT", "POWERCOMMSCADA_TEST_OBSERVATION_COMMIT_MODE",
                "POWERCOMMSCADA_TEST_APPEND_BENCHMARK_JSON"):
        env.pop(key, None)
    version = subprocess.check_output([args.mysqld, "--version"], env=env, text=True, timeout=10).strip()
    if "Ver 8." not in version or "MariaDB" in version:
        raise RuntimeError("Real MySQL 8 required")
    root = Path(tempfile.mkdtemp(prefix="powercomm-recovery-observations-"))
    server = None
    client = None
    result = {"mysqlVersion": version, "binarySha256": hashlib.sha256(executable.read_bytes()).hexdigest(), "realDatabase": True, "complete": False}
    try:
        result["phase"] = "initializing_disposable_mysql"
        data = root / "data"
        data.mkdir()
        with (root / "initialize.log").open("w") as log:
            subprocess.run([args.mysqld, "--no-defaults", "--initialize-insecure", f"--datadir={data}"], env=env, check=True, stdout=log, stderr=subprocess.STDOUT, timeout=180)
        result["phase"] = "reserving_loopback_port"
        with socket.socket() as reservation:
            reservation.bind(("127.0.0.1", 0))
            port = reservation.getsockname()[1]
        client = [args.mysql, "--no-defaults", f"--socket={root}/mysql.sock", "-uroot"]
        result["phase"] = "starting_disposable_mysql"
        server = subprocess.Popen([args.mysqld, "--no-defaults", f"--datadir={data}", "--bind-address=127.0.0.1", f"--port={port}", "--mysqlx=0", "--skip-ssl", f"--socket={root}/mysql.sock", f"--pid-file={root}/mysql.pid", f"--log-error={root}/mysql.log", *mysql_options], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        result["phase"] = "awaiting_disposable_mysql"
        deadline = time.monotonic() + 30
        while time.monotonic() < deadline:
            if server.poll() is not None:
                raise RuntimeError("Disposable MySQL startup failed")
            if subprocess.run(client + ["-e", "SELECT 1"], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=3).returncode == 0:
                break
            time.sleep(.1)
        else:
            raise RuntimeError("Disposable MySQL startup timeout")
        result["phase"] = "creating_disposable_database"
        database = ("powercommscada_recovery_observations_append_benchmark" if args.append_benchmark
                    else "powercommscada_recovery_observations_acceptance")
        subprocess.run(client + ["-e", f"CREATE DATABASE {database} CHARACTER SET utf8mb4 COLLATE utf8mb4_0900_as_cs"], env=env, check=True, timeout=10)
        env.update(POWERCOMMSCADA_TEST_MYSQL_DATABASE=database, POWERCOMMSCADA_TEST_MYSQL_PORT=str(port), POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION="1")
        if args.append_benchmark:
            result.update(scope="managed_raw_append_only", phase="checking_managed_profile",
                          mysqlOptions=mysql_options)
            result["mysqlSettings"] = append_mysql_settings(client, env, mysql_options)
            result["phase"] = "sustained_raw_append"
            report = output / "benchmark.json"
            env["POWERCOMMSCADA_TEST_APPEND_BENCHMARK_JSON"] = str(report)
            with (output / "benchmark.log").open("w") as log:
                subprocess.run([str(executable), "sustainedRawAppend"], env=env, check=True,
                               stdout=log, stderr=subprocess.STDOUT, timeout=900)
            result["appendBenchmark"] = append_summary(json.loads(report.read_text()))
            if args.compare_result:
                result["phase"] = "comparing_baseline"
                result["comparison"] = append_comparison(json.loads(Path(args.compare_result).read_text()), result)
            result.update(phase="complete", complete=True)
            return
        result["phase"] = "raw_transactions"
        with (output / "transactions.log").open("w") as log:
            subprocess.run([str(executable), "storageFrameRoundTripAndLimits", "transactionsOverlapTamperAndRoundTrip"], env=env, check=True, stdout=log, stderr=subprocess.STDOUT, timeout=90)
        if args.coverage_only:
            result["phase"] = "covered_missing_input"
            with (output / "covered_missing_input.log").open("w") as log:
                subprocess.run([str(executable), "coveredMissingSourcesRoundTripAndInstall"], env=env, check=True, stdout=log, stderr=subprocess.STDOUT, timeout=120)
            result.update(phase="complete", complete=True, scope="raw_transactions_and_covered_missing_input_only")
            return
        result["phase"] = "isolation_installation_and_nonempty_snapshot"
        with (output / "isolation.log").open("w") as log:
            subprocess.run([str(executable), "boundariesAndDurableIsolation"], env=env, check=True, stdout=log, stderr=subprocess.STDOUT, timeout=90)
        result["phase"] = "concurrent_acknowledgement_and_current_fence"
        with (output / "concurrent_ack.log").open("w") as log:
            subprocess.run([str(executable), "concurrentAcknowledgementAndCurrentFence"], env=env, check=True, stdout=log, stderr=subprocess.STDOUT, timeout=90)
        for test, phase in (("monoDelayTailAcknowledgementAndNonemptyCapture", "mono_delay_tail_ack_and_capture"),
                            ("monoRuleFamiliesAndGaps", "mono_rule_families_and_gaps"),
                            ("monoRetentionAndFreshCaptureFromCompleteCheckpoint", "mono_retention_fresh_capture")):
            result["phase"] = phase
            with (output / (phase + ".log")).open("w") as log:
                subprocess.run([str(executable), test], env=env, check=True, stdout=log, stderr=subprocess.STDOUT, timeout=120)
            result[phase] = True
        for mode in ("before_commit", "after_commit"):
            result["phase"] = "raw_" + mode
            evidence = output / (mode + ".json")
            if evidence.exists():
                raise RuntimeError("Use a fresh COMMIT evidence output directory")
            proxy = ScopeCommitProxy(port, mode, evidence, installation=1, selection="observations")
            try:
                fault_env = dict(env, POWERCOMMSCADA_TEST_OBSERVATION_PROXY_PORT=str(proxy.port), POWERCOMMSCADA_TEST_OBSERVATION_COMMIT_MODE=mode)
                with (output / (mode + ".log")).open("w") as log:
                    subprocess.run([str(executable), "commitUnknownRequiresFreshConnection"], env=fault_env, check=True, stdout=log, stderr=subprocess.STDOUT, timeout=45)
                proof = json.loads(evidence.read_text())
                if not proof.get("faultFired") or proof.get("acknowledgementDelivered") or proof.get("serverCommitAcknowledged") != (mode == "after_commit"):
                    raise RuntimeError("COMMIT proxy did not prove the selected outcome")
                result[mode] = proof
            finally:
                proxy.close()
        for mode in ("before_commit", "after_commit"):
            result["phase"] = "installation_" + mode
            evidence = output / ("installation_" + mode + ".json")
            proxy = ScopeCommitProxy(port, mode, evidence, installation=1, selection="observation_installations")
            try:
                fault_env = dict(env, POWERCOMMSCADA_TEST_OBSERVATION_PROXY_PORT=str(proxy.port), POWERCOMMSCADA_TEST_OBSERVATION_COMMIT_MODE=mode)
                with (output / ("installation_" + mode + ".log")).open("w") as log:
                    subprocess.run([str(executable), "installationCommitUnknownUsesOriginalReceipt"], env=fault_env, check=True, stdout=log, stderr=subprocess.STDOUT, timeout=180)
                proof = json.loads(evidence.read_text())
                if not proof.get("faultFired") or proof.get("acknowledgementDelivered") or proof.get("serverCommitAcknowledged") != (mode == "after_commit"):
                    raise RuntimeError("Installation COMMIT outcome was not proved")
                result["installation_" + mode] = proof
            finally:
                proxy.close()
        for test, selection, label in (("monoRawCommitUnknownRequiresFreshConnection", "observations", "mono_raw"),
                                       ("monoInstallationCommitUnknownUsesOriginalReceipt", "observation_installations", "mono_installation")):
            for mode in ("before_commit", "after_commit"):
                phase = label + "_" + mode
                result["phase"] = phase
                evidence = output / (phase + ".json")
                if evidence.exists():
                    raise RuntimeError("Use a fresh schema2 COMMIT evidence output directory")
                proxy = ScopeCommitProxy(port, mode, evidence, installation=1, selection=selection)
                try:
                    fault_env = dict(env, POWERCOMMSCADA_TEST_OBSERVATION_PROXY_PORT=str(proxy.port), POWERCOMMSCADA_TEST_OBSERVATION_COMMIT_MODE=mode)
                    with (output / (phase + ".log")).open("w") as log:
                        subprocess.run([str(executable), test], env=fault_env, check=True, stdout=log, stderr=subprocess.STDOUT, timeout=120)
                    proof = json.loads(evidence.read_text())
                    if not proof.get("faultFired") or proof.get("acknowledgementDelivered") or proof.get("serverCommitAcknowledged") != (mode == "after_commit"):
                        raise RuntimeError("Schema2 original operation COMMIT outcome was not proved")
                    result[phase] = proof
                finally:
                    proxy.close()
        # Keep the larger group fixtures out of preceding snapshot inventories.
        result["phase"] = "four_frame_group_transactions"
        group_database = database + "_groups"
        subprocess.run(client + ["-e", f"CREATE DATABASE {group_database} CHARACTER SET utf8mb4 COLLATE utf8mb4_0900_as_cs"], env=env, check=True, timeout=10)
        group_env = dict(env, POWERCOMMSCADA_TEST_MYSQL_DATABASE=group_database)
        with (output / "group_transactions.log").open("w") as log:
            subprocess.run([str(executable), "groupTransactionsRollbackAndExactReplay"], env=group_env, check=True, stdout=log, stderr=subprocess.STDOUT, timeout=120)
        result["four_frame_group_transactions"] = {"complete": True, "frames": 4, "records": 4096,
            "memberAndHeadRollback": True, "exactReplayAndOverlap": True, "singleFrameLimitPreserved": True,
            "isolatedDatabase": True}
        for mode in ("before_commit", "after_commit"):
            phase = "group_" + mode
            result["phase"] = phase
            evidence = output / (phase + ".json")
            if evidence.exists():
                raise RuntimeError("Use a fresh four-frame COMMIT evidence output directory")
            proxy = ScopeCommitProxy(port, mode, evidence, installation=1, selection="observations")
            try:
                fault_env = dict(group_env, POWERCOMMSCADA_TEST_OBSERVATION_PROXY_PORT=str(proxy.port), POWERCOMMSCADA_TEST_OBSERVATION_COMMIT_MODE=mode)
                with (output / (phase + ".log")).open("w") as log:
                    subprocess.run([str(executable), "groupCommitUnknownRequiresFreshConnection"], env=fault_env, check=True, stdout=log, stderr=subprocess.STDOUT, timeout=120)
                proof = json.loads(evidence.read_text())
                if not proof.get("faultFired") or proof.get("acknowledgementDelivered") or proof.get("serverCommitAcknowledged") != (mode == "after_commit"):
                    raise RuntimeError("Four-frame original operation COMMIT outcome was not proved")
                result[phase] = dict(proof, frames=4, records=4096, exactRetry=True)
            finally:
                proxy.close()
        # Keep the deterministic old-lock reproduction and writer stress in a
        # separate database; it must not enter preceding source-catalog captures.
        result["phase"] = "retention_guard_concurrent_writers"
        guard_database = database + "_guard"
        subprocess.run(client + ["-e", f"CREATE DATABASE {guard_database} CHARACTER SET utf8mb4 COLLATE utf8mb4_0900_as_cs"], env=env, check=True, timeout=10)
        guard_env = dict(env, POWERCOMMSCADA_TEST_MYSQL_DATABASE=guard_database)
        guard_log = output / "retention_guard_concurrent_writers.log"
        with guard_log.open("w") as log:
            subprocess.run([str(executable), "retentionGuardSerializesTwoRawNodesAndCalculatedHistory"], env=guard_env, check=True, stdout=log, stderr=subprocess.STDOUT, timeout=180)
        evidence = guard_log.read_text(errors="replace")
        if "HISTORY_RETENTION_GUARD_LOCK_MYSQL_1205" not in evidence or "GUARD_CONCURRENT_WRITERS" not in evidence:
            raise RuntimeError("Shared retention guard regression did not report both timeout and writer completion")
        result["retention_guard_concurrent_writers"] = {"complete": True, "writers": 3, "rounds": 64,
            "newInputTransactions": 192, "duplicateTransactions": 192,
            "concurrentBootstrap": True, "sameStreamReplay": True, "sameSampleReplay": True,
            "damagedGuardRejected": True, "sharedWritersBlockCleanup": True,
            "cleanupBlocksSharedWriters": True, "sharedGuardTimeoutNativeError": 1205,
            "oldUpgradeNativeError": 1213, "guardTimeoutNativeError": 1205, "isolatedDatabase": True}
        result["phase"] = "complete"
        result["complete"] = True
    finally:
        if server and server.poll() is None:
            if client:
                subprocess.run(client + ["-e", "SHUTDOWN"], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=10)
            try:
                server.wait(timeout=90)
            except subprocess.TimeoutExpired:
                server.kill()
                server.wait(timeout=5)
        result["cleanupCompleted"] = server is None or server.poll() is not None
        (output / "result.json").write_text(json.dumps(result, indent=2) + "\n")
        if result["cleanupCompleted"]:
            shutil.rmtree(root)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    modes = parser.add_mutually_exclusive_group()
    modes.add_argument("--append-benchmark", action="store_true",
                       help="Run only 160 x 2,048 validated schema-1 rows on a disposable managed MySQL profile")
    parser.add_argument("--compare-result", help="Completed baseline result.json from --append-benchmark")
    modes.add_argument("--coverage-only", action="store_true", help="Run raw transaction regression and covered missing-input capture/install only")
    parser.add_argument("--build-dir", required=True)
    parser.add_argument("--output", required=True)
    parser.add_argument("--mysqld", default="mysqld")
    parser.add_argument("--mysql", default="mysql")
    try:
        args = parser.parse_args()
        if args.compare_result and not args.append_benchmark:
            parser.error("--compare-result requires --append-benchmark")
        run(args)
    except (OSError, RuntimeError, subprocess.SubprocessError) as error:
        parser.exit(1, f"Recovery observation regression failed: {error}\n")
