#!/usr/bin/env python3
"""Exercise raw recovery input transactions on disposable real MySQL 8.

Inject both COMMIT outcomes through a loopback-only packet proxy. The data
directory, database, accounts and process belong exclusively to this run.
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


def run(args):
    executable = Path(args.build_dir).resolve() / "tests/integration/powercommscada_integration_mysql_recovery_observations"
    if not executable.is_file():
        raise RuntimeError("Build powercommscada_integration_mysql_recovery_observations first")
    output = Path(args.output).resolve()
    output.mkdir(parents=True, exist_ok=True)
    env = dict(os.environ)
    for key in ("MYSQL_PWD", "MYSQL_HOME", "POWERCOMMSCADA_TEST_MYSQL_PASSWORD",
                "POWERCOMMSCADA_TEST_OBSERVATION_PROXY_PORT", "POWERCOMMSCADA_TEST_OBSERVATION_COMMIT_MODE"):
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
        server = subprocess.Popen([args.mysqld, "--no-defaults", f"--datadir={data}", "--bind-address=127.0.0.1", f"--port={port}", "--mysqlx=0", "--skip-ssl", f"--socket={root}/mysql.sock", f"--pid-file={root}/mysql.pid", f"--log-error={root}/mysql.log"], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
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
        database = "powercommscada_recovery_observations_acceptance"
        subprocess.run(client + ["-e", f"CREATE DATABASE {database} CHARACTER SET utf8mb4 COLLATE utf8mb4_0900_as_cs"], env=env, check=True, timeout=10)
        env.update(POWERCOMMSCADA_TEST_MYSQL_DATABASE=database, POWERCOMMSCADA_TEST_MYSQL_PORT=str(port), POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION="1")
        result["phase"] = "raw_transactions"
        with (output / "transactions.log").open("w") as log:
            subprocess.run([str(executable), "transactionsOverlapTamperAndRoundTrip"], env=env, check=True, stdout=log, stderr=subprocess.STDOUT, timeout=90)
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
    parser.add_argument("--coverage-only", action="store_true", help="Run raw transaction regression and covered missing-input capture/install only")
    parser.add_argument("--build-dir", required=True)
    parser.add_argument("--output", required=True)
    parser.add_argument("--mysqld", default="mysqld")
    parser.add_argument("--mysql", default="mysql")
    try:
        run(parser.parse_args())
    except (OSError, RuntimeError, subprocess.SubprocessError) as error:
        parser.exit(1, f"Recovery observation regression failed: {error}\n")
