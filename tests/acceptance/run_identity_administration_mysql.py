#!/usr/bin/env python3
"""Run identity_administration persistence checks in a disposable, real MySQL 8 instance."""
import argparse
import json
import os
from pathlib import Path
import shutil
import socket
import subprocess
import sys
import tempfile
import time


def run(args):
    binary = Path(args.build_dir).resolve() / "tests/integration/powercommscada_integration_mysql_identity_administration"
    if not binary.is_file():
        raise RuntimeError("Build powercommscada_integration_mysql_identity_administration first")
    for tool in (args.mysqld, args.mysql):
        if not shutil.which(tool):
            raise RuntimeError(f"Required installed tool missing: {tool}")
    version = subprocess.check_output([args.mysqld, "--version"], text=True)
    if "Ver 8." not in version or "MariaDB" in version:
        raise RuntimeError("This regression requires real MySQL 8")
    print(version.strip(), flush=True)
    root = Path(tempfile.mkdtemp(prefix="powercommscada-identity_administration-"))
    server = None
    client = None
    try:
        data = root / "data"
        data.mkdir()
        with (root / "initialize.log").open("w") as log:
            subprocess.run([args.mysqld, "--no-defaults", "--initialize-insecure", f"--datadir={data}"],
                           check=True, stdout=log, stderr=subprocess.STDOUT, timeout=60)
        with socket.socket() as reservation:
            reservation.bind(("127.0.0.1", 0))
            port = reservation.getsockname()[1]
        client = [args.mysql, "--no-defaults", f"--socket={root}/mysql.sock", "-uroot"]
        server = subprocess.Popen([args.mysqld, "--no-defaults", f"--datadir={data}",
            "--bind-address=127.0.0.1", f"--port={port}", "--mysqlx=0", f"--socket={root}/mysql.sock",
            f"--pid-file={root}/mysql.pid", f"--log-error={root}/mysql.log"],
            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        for _ in range(150):
            if server.poll() is not None:
                raise RuntimeError("Disposable MySQL failed to start")
            if subprocess.run(client + ["-e", "SELECT 1"], stdout=subprocess.DEVNULL,
                              stderr=subprocess.DEVNULL, timeout=5).returncode == 0:
                break
            time.sleep(0.2)
        else:
            raise RuntimeError("Disposable MySQL startup timed out")
        database = "powercommscada_identity_admin_acceptance"
        subprocess.run(client + ["-e", f"CREATE DATABASE {database} CHARACTER SET utf8mb4 COLLATE utf8mb4_0900_as_cs"],
                       check=True, timeout=10)
        env = os.environ.copy()
        env.pop("POWERCOMMSCADA_TEST_MYSQL_PASSWORD", None)
        env.update(POWERCOMMSCADA_TEST_MYSQL_DATABASE=database,
                   POWERCOMMSCADA_TEST_MYSQL_PORT=str(port), POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION="1")
        subprocess.run([str(binary)], env=env, check=True, timeout=120)
        for suite, extra_database in (
            ("shared_audit", "powercommscada_audit_acceptance"),
            ("identity_maintenance", "powercommscada_identity_maintenance_acceptance"),
        ):
            extra_binary = Path(args.build_dir).resolve() / f"tests/integration/powercommscada_integration_mysql_{suite}"
            if not extra_binary.is_file():
                raise RuntimeError(f"Build powercommscada_integration_mysql_{suite} first")
            subprocess.run(client + ["-e", f"CREATE DATABASE {extra_database} CHARACTER SET utf8mb4 COLLATE utf8mb4_0900_as_cs"],
                           check=True, timeout=10)
            extra_env = env.copy()
            extra_env["POWERCOMMSCADA_TEST_MYSQL_DATABASE"] = extra_database
            subprocess.run([str(extra_binary)], env=extra_env, check=True, timeout=120)
        defaults = root / "archive-client.cnf"
        defaults.write_text(f"[client]\nuser=root\nsocket={root}/mysql.sock\n", encoding="utf-8")
        defaults.chmod(0o600)
        archive_tool = Path(__file__).resolve().parents[2] / "tools/ops/audit_archive.py"
        archive = root / "audit-archive"
        capture = subprocess.check_output([sys.executable, str(archive_tool), "export",
            "--defaults-file", str(defaults), "--database", database, "--project", "default-project",
            "--output", str(archive)], text=True, timeout=40)
        manifest = json.loads(capture)
        subprocess.run([sys.executable, str(archive_tool), "verify", str(archive),
            "--expected-manifest-sha256", manifest["manifestSha256"]], check=True, timeout=10)
        if args.serve_for_review:
            with socket.socket() as reservation:
                reservation.bind(("127.0.0.1", 0))
                http_port = reservation.getsockname()[1]
            configuration = {"schemaVersion": 1, "http": {"listenAddress": "127.0.0.1", "port": http_port},
                "identity": {"enabled": True, "allowedOrigins": [f"http://127.0.0.1:{http_port}"],
                    "mysql": {"host": "127.0.0.1", "port": port, "databaseName": database,
                        "username": "root", "allowEmptyPassword": True},
                    "passwordPepperSecretRefs": {"identity.password.pepper.v1": "env:POWERCOMMSCADA_IDENTITY_REVIEW_PEPPER"}}}
            config_file = root / "server.json"
            config_file.write_text(json.dumps(configuration), encoding="utf-8")
            review_env = env.copy()
            review_env.update(POWERCOMMSCADA_IDENTITY_REVIEW_PEPPER="p" * 32, POWERCOMMSCADA_INSECURE_LAN_HTTP="1")
            service_binary = Path(args.build_dir).resolve() / "server/app/powercommscada-server"
            service_log = (root / "service.log").open("w")
            service = subprocess.Popen([str(service_binary), "-c", str(config_file)], env=review_env,
                stdout=service_log, stderr=subprocess.STDOUT)
            try:
                time.sleep(1)
                if service.poll() is not None:
                    raise RuntimeError(f"Review service exited; see {root}/service.log")
                print(f"IDENTITY_REVIEW_URL=http://127.0.0.1:{http_port} REVIEW_LOG={root}/service.log", flush=True)
                while input("Press Enter to stop, or r then Enter to restart the disposable review service: ").strip().lower() == "r":
                    service.terminate()
                    service.wait(timeout=30)
                    service = subprocess.Popen([str(service_binary), "-c", str(config_file)], env=review_env,
                        stdout=service_log, stderr=subprocess.STDOUT)
                    time.sleep(1)
                    if service.poll() is not None:
                        raise RuntimeError("Restarted review service failed")
                    print(f"IDENTITY_REVIEW_URL=http://127.0.0.1:{http_port}", flush=True)
            finally:
                if service.poll() is None:
                    service.terminate()
                    service.wait(timeout=30)
                service_log.close()
    finally:
        if server is not None and server.poll() is None:
            if client is not None:
                subprocess.run(client + ["-e", "SHUTDOWN"], stdout=subprocess.DEVNULL,
                               stderr=subprocess.DEVNULL, timeout=10)
            try:
                server.wait(timeout=20)
            except subprocess.TimeoutExpired:
                server.kill()
                server.wait(timeout=10)
        if server is None or server.poll() is not None:
            shutil.rmtree(root)
        else:
            print(f"MySQL still running; preserved {root}", flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", required=True)
    parser.add_argument("--mysqld", default="mysqld")
    parser.add_argument("--mysql", default="mysql")
    parser.add_argument("--serve-for-review", action="store_true", help="After tests, serve the disposable SCADA instance on loopback until Enter is pressed")
    try:
        run(parser.parse_args())
    except (OSError, RuntimeError, subprocess.SubprocessError) as error:
        parser.exit(1, f"Identity administration regression failed: {error}\n")
