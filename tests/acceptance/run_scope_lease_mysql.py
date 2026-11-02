#!/usr/bin/env python3
"""Exercise SCADA's instance lease with real MySQL 8 and independent processes."""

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
import urllib.error
import urllib.request

from installed_runtime import (product_environment, resolve_product_executable,
                               validate_product_overrides)


def free_port():
    with socket.socket() as reservation:
        reservation.bind(("127.0.0.1", 0))
        return reservation.getsockname()[1]


def wait_for(predicate, label, timeout=10):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if predicate():
            return
        time.sleep(0.05)
    raise RuntimeError(f"Timed out: {label}")


def healthy(port):
    try:
        with urllib.request.urlopen(f"http://127.0.0.1:{port}/api/v1/health", timeout=0.4) as response:
            return response.status == 200
    except (OSError, urllib.error.URLError):
        return False


def run(args):
    validate_product_overrides()
    build = Path(args.build_dir).resolve()
    executable = resolve_product_executable("scada", build / "server/app/powercommscada-server")
    fixture = build / "tests/integration/powercommscada_integration_mysql_identity_maintenance"
    for file in (executable, fixture):
        if not file.is_file():
            raise RuntimeError(f"Build required target: {file.name}")
    for tool in (args.mysqld, args.mysql):
        if not shutil.which(tool):
            raise RuntimeError(f"Required installed tool missing: {tool}")
    mysql_version = subprocess.check_output([args.mysqld, "--version"], text=True).strip()
    if "Ver 8." not in mysql_version or "MariaDB" in mysql_version:
        raise RuntimeError("Real MySQL 8 is required")
    output = Path(args.output).resolve()
    output.mkdir(parents=True, exist_ok=True)
    root = Path(tempfile.mkdtemp(prefix="powercomm-scope-lease-"))
    mysql_server = None
    services = []
    logs = []
    mysql_client = None
    evidence = {"mysqlVersion": mysql_version,
                "serverExecutable": str(executable),
                "serverSha256": hashlib.sha256(executable.read_bytes()).hexdigest(),
                "realProcesses": True, "databaseCommitUnknownInjected": False}
    try:
        data = root / "data"
        data.mkdir()
        with (root / "initialize.log").open("w") as log:
            subprocess.run([args.mysqld, "--no-defaults", "--initialize-insecure", f"--datadir={data}"],
                           check=True, stdout=log, stderr=subprocess.STDOUT, timeout=60)
        sql_port = free_port()
        mysql_client = [args.mysql, "--no-defaults", f"--socket={root}/mysql.sock", "-uroot", "-N", "-B"]
        mysql_server = subprocess.Popen([args.mysqld, "--no-defaults", f"--datadir={data}",
            "--bind-address=127.0.0.1", f"--port={sql_port}", "--mysqlx=0", f"--socket={root}/mysql.sock",
            f"--pid-file={root}/mysql.pid", f"--log-error={root}/mysql.log"],
            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)

        def sql(statement, capture=False):
            return subprocess.run(mysql_client + ["-e", statement], check=True, text=True,
                                  stdout=subprocess.PIPE if capture else subprocess.DEVNULL,
                                  stderr=subprocess.PIPE, timeout=5).stdout

        def mysql_ready():
            if mysql_server.poll() is not None:
                raise RuntimeError("Disposable MySQL exited")
            return subprocess.run(mysql_client + ["-e", "SELECT 1"], stdout=subprocess.DEVNULL,
                                  stderr=subprocess.DEVNULL, timeout=2).returncode == 0

        wait_for(mysql_ready, "disposable MySQL", 30)
        database = "powercommscada_identity_maintenance_lease_process"
        sql(f"CREATE DATABASE {database} CHARACTER SET utf8mb4 COLLATE utf8mb4_0900_as_cs")
        env = os.environ.copy()
        env.pop("POWERCOMMSCADA_TEST_MYSQL_PASSWORD", None)
        env.update(POWERCOMMSCADA_TEST_MYSQL_DATABASE=database,
                   POWERCOMMSCADA_TEST_MYSQL_PORT=str(sql_port),
                   POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION="1")
        with (output / "lease-repository.log").open("w") as log:
            subprocess.run([str(fixture), "leaseCasRecoveryAndAuditRollback"], env=env, check=True,
                           stdout=log, stderr=subprocess.STDOUT, timeout=120)
        evidence["realRepositoryKillAndPreparedGuard"] = True
        loader_database = "powercommscada_identity_maintenance_loader"
        sql(f"CREATE DATABASE {loader_database} CHARACTER SET utf8mb4 COLLATE utf8mb4_0900_as_cs")
        loader_env = env.copy()
        loader_env["POWERCOMMSCADA_TEST_MYSQL_DATABASE"] = loader_database
        with (output / "scope-loader.log").open("w") as log:
            subprocess.run([str(fixture), "committedScopeGraphLoaderFailureNeverReopensOldView"],
                           env=loader_env, check=True, stdout=log, stderr=subprocess.STDOUT, timeout=60)
        evidence["realSqlPendingAndLoaderFailure"] = True

        def start_service(label):
            port = free_port()
            config = root / f"{label}.json"
            config.write_text(json.dumps({"schemaVersion": 1,
                "http": {"listenAddress": "127.0.0.1", "port": port},
                "identity": {"enabled": True, "allowedOrigins": [f"http://127.0.0.1:{port}"],
                    "mysql": {"host": "127.0.0.1", "port": sql_port, "databaseName": database,
                              "username": "root", "allowEmptyPassword": True},
                    "passwordPepperSecretRefs": {"identity.password.pepper.v1": "env:SCOPE_LEASE_TEST_PEPPER"}}}), encoding="utf-8")
            config.chmod(0o600)
            child_env = env.copy()
            child_env["SCOPE_LEASE_TEST_PEPPER"] = "p" * 32  # Disposable fixture only.
            child_env = product_environment("scada", executable, child_env)
            log = (output / f"{label}.log").open("w")
            logs.append(log)
            process = subprocess.Popen([str(executable), "-c", str(config)], env=child_env,
                                       stdout=log, stderr=subprocess.STDOUT)
            services.append(process)
            return process, port

        first, first_port = start_service("first")
        wait_for(lambda: healthy(first_port) or first.poll() is not None, "first SCADA startup")
        if first.poll() is not None or not healthy(first_port):
            raise RuntimeError("First SCADA failed; see first.log")
        second, second_port = start_service("second")
        wait_for(lambda: second.poll() is not None, "second instance rejection")
        if second.returncode != 3 or "IAM_SERVICE_OR_RECOVERY_ALREADY_ACTIVE" not in (output / "second.log").read_text():
            raise RuntimeError("Second SCADA did not fail specifically on the occupied identity lease")
        if healthy(second_port) or not healthy(first_port):
            raise RuntimeError("Instance conflict unexpectedly changed the first service")
        evidence["secondInstance"] = {"exitCode": second.returncode, "sameDatabase": True,
                                      "differentHttpPort": True, "firstRemainedHealthy": True}
        connection = sql(f"SELECT IS_USED_LOCK(CONCAT('powercomm.iam.',LEFT(SHA2(CONCAT(@@server_uuid,':','{database}'),256),40)))", True).strip()
        if not connection.isdigit() or int(connection) < 1:
            raise RuntimeError("Running SCADA does not hold the expected named lock")
        sql(f"KILL CONNECTION {int(connection)}")
        started = time.monotonic()
        # Race a new independent process immediately against the old owner's
        # detection window. The new holder must drain the full proof lifetime.
        replacement, replacement_port = start_service("replacement")
        wait_for(lambda: first.poll() is not None, "SCADA fail-closed after real SQL lease KILL", 8)
        if first.returncode != 4 or healthy(first_port):
            raise RuntimeError("Lease loss did not stop the original SCADA with exit code 4")
        evidence["leaseLoss"] = {"realConnectionKilled": True, "exitCode": first.returncode,
                                 "secondsUntilExit": round(time.monotonic() - started, 3), "listenerClosed": True}
        wait_for(lambda: healthy(replacement_port) or replacement.poll() is not None, "replacement SCADA startup")
        if replacement.poll() is not None or not healthy(replacement_port):
            raise RuntimeError("Replacement SCADA could not acquire the released lock")
        ready_delay = time.monotonic() - started
        if ready_delay < 1.5:
            raise RuntimeError("Replacement became usable before old proof could expire")
        replacement.terminate()
        if replacement.wait(timeout=10) != 0:
            raise RuntimeError("Normal SIGTERM was misclassified as lease loss")
        evidence["replacement"] = {"healthy": True, "normalStopExitCode": 0,
                                   "startedImmediatelyAfterKill": True,
                                   "secondsUntilReady": round(ready_delay, 3),
                                   "oldProofLifetimeDrained": True}
        evidence["status"] = "passed"
        (output / "lease-process.json").write_text(json.dumps(evidence, indent=2) + "\n", encoding="utf-8")
        print("PASS: real MySQL KILL, prepared guard invalidation, independent SCADA conflict, fail-closed exit and normal replacement stop")
    finally:
        cleanup_completed = True
        for process in services:
            if process.poll() is None:
                process.terminate()
                try:
                    process.wait(timeout=10)
                except subprocess.TimeoutExpired:
                    process.kill()
                    process.wait(timeout=5)
            cleanup_completed &= process.poll() is not None
        for log in logs:
            log.close()
        if mysql_server is not None and mysql_server.poll() is None:
            if mysql_client:
                subprocess.run(mysql_client + ["-e", "SHUTDOWN"], stdout=subprocess.DEVNULL,
                               stderr=subprocess.DEVNULL, timeout=5)
            try:
                mysql_server.wait(timeout=15)
            except subprocess.TimeoutExpired:
                mysql_server.kill()
                mysql_server.wait(timeout=5)
        cleanup_completed &= mysql_server is None or mysql_server.poll() is not None
        shutil.rmtree(root)
        evidence["cleanupCompleted"] = cleanup_completed
        (output / "lease-process.json").write_text(json.dumps(evidence, indent=2) + "\n", encoding="utf-8")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", required=True)
    parser.add_argument("--output", required=True)
    parser.add_argument("--mysqld", default="mysqld")
    parser.add_argument("--mysql", default="mysql")
    try:
        run(parser.parse_args())
    except (OSError, RuntimeError, subprocess.SubprocessError) as error:
        parser.exit(1, f"Scope lease acceptance failed: {error}\n")
