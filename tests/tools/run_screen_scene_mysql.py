#!/usr/bin/env python3
"""Run screen-scene persistence regression in a new, disposable real MySQL 8 instance."""
import argparse
import os
from pathlib import Path
import shutil
import socket
import subprocess
import tempfile
import time


def run(args):
    binary = Path(args.build_dir).resolve() / "tests/integration/powercommscada_integration_mysql_screen_scene"
    if not binary.is_file():
        raise RuntimeError("Build powercommscada_integration_mysql_screen_scene first")
    for tool in (args.mysqld, args.mysql):
        if not shutil.which(tool):
            raise RuntimeError(f"Required installed tool missing: {tool}")
    version = subprocess.check_output([args.mysqld, "--version"], text=True)
    if "Ver 8." not in version or "MariaDB" in version:
        raise RuntimeError("This regression requires real MySQL 8")
    print(version.strip(), flush=True)
    root = Path(tempfile.mkdtemp(prefix="powercommscada-screen-scene-"))
    server = None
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
            database = "powercommscada_screen_scene_status_only" if args.status_only else "powercommscada_screen_scene_acceptance"
            subprocess.run(client + ["-e", f"CREATE DATABASE {database} CHARACTER SET utf8mb4 COLLATE utf8mb4_0900_as_cs"], check=True, timeout=10)
            env = os.environ.copy()
            env.pop("POWERCOMMSCADA_TEST_MYSQL_PASSWORD", None)
            env.update(POWERCOMMSCADA_TEST_MYSQL_DATABASE=database,
                       POWERCOMMSCADA_TEST_MYSQL_PORT=str(port), POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION="1",
                       POWERCOMMSCADA_TEST_SCREEN_STATUS_ONLY="1" if args.status_only else "0")
            print("Screen fixture: status-only" if args.status_only else "Screen fixture: primary binding", flush=True)
            subprocess.run([str(binary)], env=env, check=True, timeout=60)
        finally:
            subprocess.run(client + ["-e", "SHUTDOWN"], stdout=subprocess.DEVNULL,
                           stderr=subprocess.DEVNULL, timeout=10)
            try:
                server.wait(timeout=20)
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
    parser.add_argument("--status-only", action="store_true",
                        help="Use an auxiliary trip status binding with no primary binding")
    try:
        run(parser.parse_args())
    except (OSError, RuntimeError, subprocess.SubprocessError) as error:
        parser.exit(1, f"Screen scene regression failed: {error}\n")
