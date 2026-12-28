#!/usr/bin/env python3
"""Run equipment persistence checks in a disposable, real MySQL 8 instance."""
import argparse
import os
from pathlib import Path
import shutil
import socket
import subprocess
import tempfile
import time


def run(args):
    target = getattr(args, "target", "equipment")
    if target not in ("equipment", "engineering", "runtime_bundle", "reports", "forward_node_trust", "alarm_pipeline", "event_history", "statistics"):
        raise RuntimeError("Unsupported disposable regression target")
    binary = Path(args.build_dir).resolve() / f"tests/integration/powercommscada_integration_mysql_{target}"
    if not binary.is_file():
        raise RuntimeError(f"Build powercommscada_integration_mysql_{target} first")
    for tool in (args.mysqld, args.mysql):
        if not shutil.which(tool):
            raise RuntimeError(f"Required installed tool missing: {tool}")
    version = subprocess.check_output([args.mysqld, "--version"], text=True)
    if "Ver 8." not in version or "MariaDB" in version:
        raise RuntimeError("This regression requires real MySQL 8")
    print(version.strip(), flush=True)
    root = Path(tempfile.mkdtemp(prefix=f"powercommscada-{target}-"))
    server = None
    client = None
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
        # Exercise the same packet budget as the managed SCADA instance.
        site_options = ["--max-allowed-packet=268435456", "--innodb-buffer-pool-size=67108864", "--skip-log-bin"] if (
            target == "engineering" and os.environ.get("POWERCOMMSCADA_TEST_SITE_GLB")) else []
        server = subprocess.Popen([args.mysqld, "--no-defaults", f"--datadir={data}", *site_options,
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
        database = f"powercommscada_{target}_acceptance"
        subprocess.run(client + ["-e", f"CREATE DATABASE {database} CHARACTER SET utf8mb4 COLLATE utf8mb4_0900_as_cs"],
                       check=True, timeout=10)
        env = os.environ.copy()
        env.pop("POWERCOMMSCADA_TEST_MYSQL_PASSWORD", None)
        env.update(POWERCOMMSCADA_TEST_MYSQL_DATABASE=database,
                   POWERCOMMSCADA_TEST_MYSQL_PORT=str(port), POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION="1")
        commit_scale = target == "engineering" and env.get("POWERCOMMSCADA_ENGINEERING_COMMIT_SCALE") == "1"
        if commit_scale:
            env["QTEST_FUNCTION_TIMEOUT"] = "1200000"
        subprocess.run([str(binary), *getattr(args, "test_functions", [])], env=env, check=True,
                       timeout=1800 if commit_scale else 1800 if target == "reports" and (os.environ.get("POWERCOMMSCADA_REPORT_SCALE")=="1" or os.environ.get("POWERCOMMSCADA_SOE_SCALE")=="1") else 900 if target == "runtime_bundle" else 600 if target == "engineering" else 120)
    finally:
        if server is not None and server.poll() is None:
            if client is not None:
                subprocess.run(client + ["-e", "SHUTDOWN"], stdout=subprocess.DEVNULL,
                               stderr=subprocess.DEVNULL, timeout=10)
            try:
                server.wait(timeout=90)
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
    parser.add_argument("--target", choices=("equipment", "engineering", "runtime_bundle", "reports", "forward_node_trust", "alarm_pipeline", "event_history", "statistics"), default="equipment")
    parser.add_argument("--test-function", dest="test_functions", action="append", default=[], help="Run selected QtTest functions in this disposable database")
    parser.add_argument("--mysqld", default="mysqld")
    parser.add_argument("--mysql", default="mysql")
    try:
        run(parser.parse_args())
    except (OSError, RuntimeError, subprocess.SubprocessError) as error:
        parser.exit(1, f"Equipment regression failed: {error}\n")
