#!/usr/bin/env python3
"""Run only the durable Forward event regression in disposable real MySQL 8."""
import argparse
import os
from pathlib import Path
import shutil
import signal
import socket
import subprocess
import tempfile
import time


def run(args):
    env = os.environ.copy()
    env.pop("POWERCOMMSCADA_TEST_MYSQL_PASSWORD", None)
    env.pop("MYSQL_PWD", None)
    binary = Path(args.build_dir).resolve() / "tests/integration/powercommscada_integration_forward_event_delivery"
    if not binary.is_file():
        raise RuntimeError("Build powercommscada_integration_forward_event_delivery first")
    for tool in (args.mysqld, args.mysql):
        if not shutil.which(tool):
            raise RuntimeError(f"Required installed tool missing: {tool}")
    version = subprocess.check_output([args.mysqld, "--version"], text=True, env=env)
    if "Ver 8." not in version or "MariaDB" in version:
        raise RuntimeError("This regression requires real MySQL 8")
    print(version.strip(), flush=True)
    root = Path(tempfile.mkdtemp(prefix="powercommscada-forward-events-"))
    server = None
    try:
        data = root / "data"
        data.mkdir()
        with (root / "initialize.log").open("w") as log:
            subprocess.run([args.mysqld, "--no-defaults", "--initialize-insecure", f"--datadir={data}"],
                           check=True, stdout=log, stderr=subprocess.STDOUT, timeout=60, env=env)
        with socket.socket() as reservation:
            reservation.bind(("127.0.0.1", 0))
            port = reservation.getsockname()[1]
        client = [args.mysql, "--no-defaults", f"--socket={root}/mysql.sock", "-uroot"]
        server = subprocess.Popen([args.mysqld, "--no-defaults", f"--datadir={data}",
            "--bind-address=127.0.0.1", f"--port={port}", "--mysqlx=0", f"--socket={root}/mysql.sock",
            f"--pid-file={root}/mysql.pid", f"--log-error={root}/mysql.log"],
            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, env=env)
        try:
            for _ in range(150):
                if server.poll() is not None:
                    raise RuntimeError("Disposable MySQL failed to start")
                if subprocess.run(client + ["-e", "SELECT 1"], stdout=subprocess.DEVNULL,
                                  stderr=subprocess.DEVNULL, timeout=5, env=env).returncode == 0:
                    break
                time.sleep(0.2)
            else:
                raise RuntimeError("Disposable MySQL startup timed out")
            database = "powercommscada_events_acceptance"
            subprocess.run(client + ["-e", f"CREATE DATABASE {database} CHARACTER SET utf8mb4 COLLATE utf8mb4_0900_as_cs"],
                           check=True, timeout=10, env=env)
            env.update(POWERCOMMSCADA_TEST_MYSQL_HOST="127.0.0.1", POWERCOMMSCADA_TEST_MYSQL_USERNAME="root",
                       POWERCOMMSCADA_TEST_MYSQL_DATABASE=database,
                       POWERCOMMSCADA_TEST_MYSQL_PORT=str(port), POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION="1")
            regression = subprocess.Popen([str(binary), "durableEventsAcrossTlsLossAndProcessRestart"],
                                          env=env, start_new_session=os.name == "posix")
            try:
                return_code = regression.wait(timeout=180)
                if return_code:
                    raise subprocess.CalledProcessError(return_code, str(binary))
            finally:
                # On timeout or a test crash, its independent Forward belongs
                # to this group and must stop before the disposable DB exits.
                if os.name == "posix":
                    try:
                        os.killpg(regression.pid, signal.SIGTERM)
                    except ProcessLookupError:
                        pass
                elif regression.poll() is None:
                    regression.terminate()
                try:
                    regression.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    if os.name == "posix":
                        try:
                            os.killpg(regression.pid, signal.SIGKILL)
                        except ProcessLookupError:
                            pass
                    else:
                        regression.kill()
                    regression.wait(timeout=10)
                if os.name == "posix":
                    try:
                        os.killpg(regression.pid, signal.SIGKILL)
                    except ProcessLookupError:
                        pass
        finally:
            try:
                subprocess.run(client + ["-e", "SHUTDOWN"], stdout=subprocess.DEVNULL,
                               stderr=subprocess.DEVNULL, timeout=10, env=env)
            except (OSError, subprocess.SubprocessError):
                if server.poll() is None:
                    server.terminate()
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
    try:
        run(parser.parse_args())
    except (OSError, RuntimeError, subprocess.SubprocessError) as error:
        parser.exit(1, f"Forward event regression failed: {error}\n")
