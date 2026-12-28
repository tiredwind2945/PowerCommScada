#!/usr/bin/env python3
"""Run alarm-rule persistence regression in a new, disposable real MySQL 8 instance."""
import argparse
import os
from pathlib import Path
import shutil
import socket
import subprocess
import tempfile
import time


def run(args):
    binary = Path(args.build_dir).resolve() / "tests/integration/powercommscada_integration_mysql_alarm_rule"
    if not args.only_anchor_test and not binary.is_file():
        raise RuntimeError("Build powercommscada_integration_mysql_alarm_rule first")
    tests = [] if args.only_anchor_test or args.only_pipeline_test else [(binary, "powercommscada_alarm_rule_acceptance")]
    if args.runtime_test and not args.only_anchor_test and not args.only_pipeline_test:
        runtime_binary = binary.with_name("powercommscada_integration_mysql_alarm_runtime")
        if not runtime_binary.is_file():
            raise RuntimeError("Build powercommscada_integration_mysql_alarm_runtime first")
        tests.append((runtime_binary, "powercommscada_alarm_runtime_acceptance"))
    if (args.pipeline_test or args.only_pipeline_test) and not args.only_anchor_test:
        pipeline_binary = binary.with_name("powercommscada_integration_mysql_alarm_pipeline")
        if not pipeline_binary.is_file():
            raise RuntimeError("Build powercommscada_integration_mysql_alarm_pipeline first")
        tests.append((pipeline_binary, "powercommscada_alarm_pipeline_acceptance"))
    if args.event_workers_test and not args.only_anchor_test:
        workers_binary = binary.with_name("powercommscada_integration_mysql_event_recovery_workers")
        if not workers_binary.is_file():
            raise RuntimeError("Build powercommscada_integration_mysql_event_recovery_workers first")
        tests.append((workers_binary, "powercommscada_event_workers_acceptance"))
    if args.recovery_test and not args.only_anchor_test:
        recovery_binary = binary.with_name("powercommscada_integration_mysql_alarm_recovery")
        if not recovery_binary.is_file():
            raise RuntimeError("Build powercommscada_integration_mysql_alarm_recovery first")
        tests.append((recovery_binary, "powercommscada_alarm_recovery_acceptance"))
    if args.anchor_test or args.only_anchor_test:
        anchor_binary = binary.with_name("powercommscada_integration_mysql_alarm_anchor")
        if not anchor_binary.is_file():
            raise RuntimeError("Build powercommscada_integration_mysql_alarm_anchor first")
        tests.append((anchor_binary, "powercommscada_alarm_anchor_acceptance"))
    for tool in (args.mysqld, args.mysql):
        if not shutil.which(tool):
            raise RuntimeError(f"Required installed tool missing: {tool}")
    version = subprocess.check_output([args.mysqld, "--version"], text=True)
    if "Ver 8." not in version or "MariaDB" in version:
        raise RuntimeError("This regression requires real MySQL 8")
    print(version.strip(), flush=True)
    root = Path(tempfile.mkdtemp(prefix="powercommscada-alarm-rule-"))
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
        server = subprocess.Popen([args.mysqld, "--no-defaults", f"--datadir={data}",
            "--bind-address=127.0.0.1", f"--port={port}", "--mysqlx=0", f"--socket={root}/mysql.sock",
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
            for test_binary, database in tests:
                subprocess.run(client + ["-e", f"CREATE DATABASE {database} CHARACTER SET utf8mb4 COLLATE utf8mb4_0900_as_cs"], check=True, timeout=10)
                env = os.environ.copy()
                env.pop("POWERCOMMSCADA_TEST_MYSQL_PASSWORD", None)
                env.update(POWERCOMMSCADA_TEST_MYSQL_DATABASE=database,
                           POWERCOMMSCADA_TEST_MYSQL_PORT=str(port), POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION="1")
                # Process budget includes schema migrations, the 20k-point
                # fixture and multi-connection fault/rollback cases. The
                # individual database transactions keep their own deadlines.
                process_timeout = {
                    "powercommscada_integration_mysql_alarm_pipeline": 120,
                    "powercommscada_integration_mysql_alarm_anchor": 180,
                }.get(test_binary.name, 60)
                subprocess.run([str(test_binary)], env=env, check=True, timeout=process_timeout)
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
    parser.add_argument("--mysqld", default="mysqld")
    parser.add_argument("--mysql", default="mysql")
    parser.add_argument("--runtime-test", action="store_true", help="Also run the alarm runtime transaction regression in a separate disposable database")
    parser.add_argument("--only-pipeline-test", action="store_true", help="Run only the worker pipeline regression in a disposable database")
    parser.add_argument("--pipeline-test", action="store_true", help="Also verify worker connection reuse, publication checks and failure recovery in a separate disposable database")
    parser.add_argument("--event-workers-test", action="store_true", help="Also verify event recovery connection reuse and reconnection in a separate disposable database")
    parser.add_argument("--recovery-test", action="store_true", help="Also verify isolated alarm recovery atomicity in a separate disposable database")
    parser.add_argument("--anchor-test", action="store_true", help="Also verify authenticated alarm anchors in a separate disposable database")
    parser.add_argument("--only-anchor-test", action="store_true", help="Run only the alarm anchor transaction regression, without repeating other alarm suites")
    try:
        run(parser.parse_args())
    except (OSError, RuntimeError, subprocess.SubprocessError) as error:
        parser.exit(1, f"Alarm rule regression failed: {error}\n")
