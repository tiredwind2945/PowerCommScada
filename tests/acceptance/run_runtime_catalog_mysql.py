#!/usr/bin/env python3
"""Run runtime-catalog checks in a new disposable real MySQL 8 instance.

Only the runtime-catalog integration target is executed. The server binds
loopback, uses an empty temporary datadir and is stopped before data removal.
No existing MySQL instance, database or physical device is accessed.
"""
import argparse
import os
from pathlib import Path
import shutil
import socket
import subprocess
import tempfile
import time


def run(args):
    binary = Path(args.build_dir).resolve() / "tests/integration/powercommscada_integration_mysql_runtime_catalog"
    if not binary.is_file():
        raise RuntimeError("Build powercommscada_integration_mysql_runtime_catalog first")
    for tool in (args.mysqld, args.mysql):
        if not shutil.which(tool):
            raise RuntimeError(f"Required installed tool missing: {tool}")
    env = {key: value for key, value in os.environ.items()
           if key != "MYSQL_PWD" and not key.startswith("POWERCOMMSCADA_")}
    env.update(POWERCOMMSCADA_TEST_MYSQL_HOST="127.0.0.1",
               POWERCOMMSCADA_TEST_MYSQL_USERNAME="root",
               POWERCOMMSCADA_REQUIRE_QMYSQL="1")
    version = subprocess.check_output([args.mysqld, "--version"], text=True,
                                      timeout=10, env=env)
    if "Ver 8." not in version or "MariaDB" in version:
        raise RuntimeError("This regression requires real MySQL 8")
    print(version.strip(), flush=True)
    root = Path(tempfile.mkdtemp(prefix="powercommscada-runtime-catalog-"))
    server = None
    client = None
    try:
        data = root / "data"
        data.mkdir()
        with (root / "initialize.log").open("w") as log:
            subprocess.run([args.mysqld, "--no-defaults", "--initialize-insecure",
                            f"--datadir={data}"], check=True, stdout=log,
                           stderr=subprocess.STDOUT, timeout=60, env=env)
        with socket.socket() as reservation:
            reservation.bind(("127.0.0.1", 0))
            port = reservation.getsockname()[1]
        client = [args.mysql, "--no-defaults", f"--socket={root}/mysql.sock", "-uroot"]
        server = subprocess.Popen([args.mysqld, "--no-defaults", f"--datadir={data}",
            "--bind-address=127.0.0.1", f"--port={port}", "--mysqlx=0",
            f"--socket={root}/mysql.sock", f"--pid-file={root}/mysql.pid",
            f"--log-error={root}/mysql.log"], stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL, env=env)
        startup_deadline = time.monotonic() + 30
        while time.monotonic() < startup_deadline:
            if server.poll() is not None:
                raise RuntimeError("Disposable MySQL failed to start")
            if subprocess.run(client + ["-e", "SELECT 1"], stdout=subprocess.DEVNULL,
                              stderr=subprocess.DEVNULL,
                              timeout=min(5, max(0.1, startup_deadline - time.monotonic())),
                              env=env).returncode == 0:
                break
            time.sleep(0.2)
        else:
            raise RuntimeError("Disposable MySQL startup timed out")
        database = "powercommscada_runtime_catalog_acceptance"
        subprocess.run(client + ["-e", f"CREATE DATABASE {database} CHARACTER SET utf8mb4 COLLATE utf8mb4_0900_as_cs"],
                       check=True, timeout=10, env=env)
        env.update(POWERCOMMSCADA_TEST_MYSQL_DATABASE=database,
                   POWERCOMMSCADA_TEST_MYSQL_PORT=str(port),
                   POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION="1")
        subprocess.run([str(binary)], check=True, timeout=120, env=env)
    finally:
        if server is not None and server.poll() is None:
            if client is not None:
                try:
                    subprocess.run(client + ["-e", "SHUTDOWN"], stdout=subprocess.DEVNULL,
                                   stderr=subprocess.DEVNULL, timeout=10, env=env)
                except (OSError, subprocess.SubprocessError):
                    pass
            try:
                server.wait(timeout=20)
            except subprocess.TimeoutExpired:
                try:
                    server.kill()
                    server.wait(timeout=10)
                except (OSError, subprocess.TimeoutExpired):
                    pass
        if server is None or server.poll() is not None:
            shutil.rmtree(root)
        else:
            raise RuntimeError(f"MySQL PID {server.pid} is still running; preserved {root}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", required=True)
    parser.add_argument("--mysqld", default="mysqld")
    parser.add_argument("--mysql", default="mysql")
    try:
        run(parser.parse_args())
    except (OSError, RuntimeError, subprocess.SubprocessError) as error:
        parser.exit(1, f"Runtime catalog regression failed: {error}\n")
