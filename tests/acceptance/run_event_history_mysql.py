#!/usr/bin/env python3
"""Run event-history persistence regression in a new, disposable real MySQL 8 instance."""

# Explicit test support paths; no production import depends on these modules.
import sys
from pathlib import Path
_test_root = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(_test_root / "tests/support"))
sys.path.insert(0, str(_test_root / "tests/acceptance"))
import argparse
import json
from mysql_commit_proxy import ScopeCommitProxy
import os
from pathlib import Path
import shutil
import socket
import subprocess
import tempfile
import time


def run(args):
    binary = Path(args.build_dir).resolve() / "tests/integration/powercommscada_integration_mysql_event_history"
    if not binary.is_file():
        raise RuntimeError("Build powercommscada_integration_mysql_event_history first")
    for tool in (args.mysqld, args.mysql):
        if not shutil.which(tool):
            raise RuntimeError(f"Required installed tool missing: {tool}")
    version = subprocess.check_output([args.mysqld, "--version"], text=True)
    if "Ver 8." not in version or "MariaDB" in version:
        raise RuntimeError("This regression requires real MySQL 8")
    print(version.strip(), flush=True)
    root = Path(tempfile.mkdtemp(prefix="powercommscada-event-history-"))
    server = None
    try:
        data = root / "data"
        data.mkdir()
        with (root / "initialize.log").open("w") as log:
            subprocess.run([args.mysqld, "--no-defaults", "--initialize-insecure", f"--datadir={data}"],
                           check=True, stdout=log, stderr=subprocess.STDOUT, timeout=180)
        with socket.socket() as reservation:
            reservation.bind(("127.0.0.1", 0))
            port = reservation.getsockname()[1]
        client = [args.mysql, "--no-defaults", f"--socket={root}/mysql.sock", "-uroot"]
        # Disposable loopback-only fault fixture: keep SQL packets visible to the
        # COMMIT-loss proxy. Production Forward/SCADA TLS is unchanged.
        server = subprocess.Popen([args.mysqld, "--no-defaults", f"--datadir={data}",
            "--bind-address=127.0.0.1", f"--port={port}", "--mysqlx=0", "--skip-ssl", f"--socket={root}/mysql.sock",
            f"--pid-file={root}/mysql.pid", f"--log-error={root}/mysql.log"],
            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        try:
            for _ in range(150):
                if server.poll() is not None:
                    raise RuntimeError("Disposable MySQL failed to start")
                if subprocess.run(client + ["-e", "SELECT 1"], stdout=subprocess.DEVNULL,
                                  stderr=subprocess.DEVNULL, timeout=5).returncode == 0:
                    break
                time.sleep(0.2)
            else:
                raise RuntimeError("Disposable MySQL startup timed out")
            database = "powercommscada_event_history_acceptance"
            subprocess.run(client + ["-e", f"CREATE DATABASE {database} CHARACTER SET utf8mb4 COLLATE utf8mb4_0900_as_cs"], check=True, timeout=10)
            env = os.environ.copy()
            env.pop("POWERCOMMSCADA_TEST_MYSQL_PASSWORD", None)
            env.pop("POWERCOMMSCADA_TEST_RETENTION_PROXY_PORT", None)
            env.pop("POWERCOMMSCADA_TEST_RETENTION_COMMIT_MODE", None)
            env.update(POWERCOMMSCADA_TEST_MYSQL_DATABASE=database,
                       POWERCOMMSCADA_TEST_MYSQL_PORT=str(port), POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION="1")
            automatic_slot = "realMySqlAutomaticHistoryCleanup"
            slots = [automatic_slot] if args.automatic_only else []
            subprocess.run([str(binary), *slots], env=env, check=True, timeout=180)
            evidence_dir = Path(args.evidence_dir).resolve() if args.evidence_dir else root / "commit-evidence"
            evidence_dir.mkdir(parents=True, exist_ok=True)
            cases = (
                ("retention", "retention_chunks", "realMySqlRetentionCommitUnknownUsesOriginalChunk"),
                ("producer_enqueue", "producer_inputs", "realMySqlProducerBatchEnqueueCommitUnknown"),
                ("producer_retire", "producer_inputs", "realMySqlProducerBatchRetireCommitUnknown"),
                ("producer_barrier_enqueue", "producer_inputs", "realMySqlProducerBarrierEnqueueCommitUnknown"),
            )
            if args.automatic_only:
                cases = ()
            cases += (("automatic_history", "automatic_history", automatic_slot),)
            for phase, selection, test_slot in cases:
                for mode in ("before_commit", "after_commit"):
                    evidence = evidence_dir / (phase + "_" + mode + ".json")
                    if evidence.exists():
                        raise RuntimeError("Use a fresh retention COMMIT evidence directory")
                    # Producer slots perform setup through the direct port and
                    # expose only the target batch transaction to this proxy.
                    proxy = ScopeCommitProxy(port, mode, evidence, installation=1, selection=selection)
                    try:
                        fault_env = dict(env, POWERCOMMSCADA_TEST_RETENTION_PROXY_PORT=str(proxy.port), POWERCOMMSCADA_TEST_RETENTION_COMMIT_MODE=mode)
                        if selection == "automatic_history":
                            case_database = database + "_" + mode
                            subprocess.run(client + ["-e", f"CREATE DATABASE {case_database} CHARACTER SET utf8mb4 COLLATE utf8mb4_0900_as_cs"], check=True, timeout=10)
                            fault_env["POWERCOMMSCADA_TEST_MYSQL_DATABASE"] = case_database
                        subprocess.run([str(binary), test_slot], env=fault_env, check=True, timeout=90)
                        proof = json.loads(evidence.read_text())
                        if (proof.get("selection") != selection or not proof.get("faultFired")
                                or proof.get("acknowledgementDelivered")
                                or proof.get("commitForwarded") != (mode == "after_commit")
                                or proof.get("serverCommitAcknowledged") != (mode == "after_commit")):
                            raise RuntimeError(phase + " COMMIT outcome was not proved")
                        print(json.dumps({"phase": phase + "_" + mode, "proof": proof}), flush=True)
                    finally:
                        proxy.close()

        finally:
            subprocess.run(client + ["-e", "SHUTDOWN"], stdout=subprocess.DEVNULL,
                           stderr=subprocess.DEVNULL, timeout=10)
            try:
                server.wait(timeout=90)
            except subprocess.TimeoutExpired:
                server.kill()
                server.wait(timeout=10)
    finally:
        if server is None or server.poll() is not None:
            shutil.rmtree(root)
        else:
            print(f"MySQL still running; preserved {root}", flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", required=True)
    parser.add_argument("--automatic-only", action="store_true", help="Run only automatic history retention, including its COMMIT recovery tests")
    parser.add_argument("--evidence-dir", help="Fresh directory for retained COMMIT fault proof JSON")
    parser.add_argument("--mysqld", default="mysqld")
    parser.add_argument("--mysql", default="mysql")
    try:
        run(parser.parse_args())
    except (OSError, RuntimeError, subprocess.SubprocessError) as error:
        parser.exit(1, f"Event history regression failed: {error}\n")
