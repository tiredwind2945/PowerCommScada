#!/usr/bin/env python3
"""Run real MySQL repositories and the browser/Forward loop in disposable databases.

Linux development acceptance only. Uses installed MySQL 8 binaries, never a
running system database. All listeners bind loopback; temporary data is deleted
after the processes stop. Dependencies and commands are documented in README.md.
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
    build = Path(args.build_dir).resolve()
    probe = build / "tests/integration/powercommscada_integration_mysql_probe"
    fixture = build / "tests/integration/powercommscada_minimal_loop_fixture"
    if not fixture.is_file() or (not args.only_browser and not probe.is_file()):
        raise RuntimeError("Build the MySQL probe and minimal-loop fixture targets first")
    for tool in (args.mysqld, args.mysql, args.node, "openssl"):
        if not shutil.which(tool):
            raise RuntimeError(f"Required executable is unavailable: {tool}")
    version = subprocess.check_output([args.mysqld, "--version"], text=True)
    if "Ver 8." not in version or "MariaDB" in version:
        raise RuntimeError("This acceptance requires MySQL 8; compatible databases are not substitutes")
    print(version.strip(), flush=True)
    root = Path(tempfile.mkdtemp(prefix="powercommscada-loop-"))
    server = None
    try:
        data = root / "data"
        data.mkdir()
        with (root / "initialize.log").open("w") as output:
            subprocess.run([args.mysqld, "--no-defaults", "--initialize-insecure",
                            f"--datadir={data}"], check=True, stdout=output,
                           stderr=subprocess.STDOUT, timeout=60)
        with socket.socket() as reservation:
            reservation.bind(("127.0.0.1", 0))
            port = reservation.getsockname()[1]
        server = subprocess.Popen([
            args.mysqld, "--no-defaults", f"--datadir={data}",
            "--bind-address=127.0.0.1", f"--port={port}", "--mysqlx=0",
            f"--socket={root}/mysql.sock", f"--pid-file={root}/mysql.pid",
            f"--log-error={root}/mysql.log"], stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL)
        client = [args.mysql, "--no-defaults", f"--socket={root}/mysql.sock", "-uroot"]
        try:
            for _ in range(150):
                if server.poll() is not None:
                    raise RuntimeError("Disposable MySQL exited during startup")
                if subprocess.run(client + ["-e", "SELECT 1"],
                                  stdout=subprocess.DEVNULL,
                                  stderr=subprocess.DEVNULL, timeout=5).returncode == 0:
                    break
                time.sleep(0.2)
            else:
                raise RuntimeError("Disposable MySQL startup timed out")
            subprocess.run(client + ["-e", "CREATE DATABASE powercommscada_probe "
                "CHARACTER SET utf8mb4 COLLATE utf8mb4_0900_ai_ci; "
                "CREATE DATABASE powercommscada_events_acceptance CHARACTER SET utf8mb4 COLLATE utf8mb4_0900_ai_ci; "
                "CREATE DATABASE powercommscada_loop_browser "
                "CHARACTER SET utf8mb4 COLLATE utf8mb4_0900_ai_ci;"], check=True, timeout=10)
            env = os.environ.copy()
            # Do not inherit an unrelated database password from the host.
            env.pop("POWERCOMMSCADA_TEST_MYSQL_PASSWORD", None)
            env.update(POWERCOMMSCADA_TEST_MYSQL_HOST="127.0.0.1",
                       POWERCOMMSCADA_TEST_MYSQL_PORT=str(port),
                       POWERCOMMSCADA_TEST_MYSQL_USERNAME="root",
                       POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION="1",
                       POWERCOMMSCADA_REQUIRE_QMYSQL="1",
                       POWERCOMMSCADA_REQUIRE_MINIMAL_LOOP="1")
            if args.browser:
                env["POWERCOMMSCADA_TEST_BROWSER"] = str(Path(args.browser).resolve())
            if not args.only_browser:
                env["POWERCOMMSCADA_TEST_MYSQL_DATABASE"] = "powercommscada_probe"
                subprocess.run([str(probe)], env=env, check=True, timeout=120)
            if args.screens:
                env["POWERCOMMSCADA_LOOP_SCREENS"] = "1"
            if args.equipment:
                env["POWERCOMMSCADA_LOOP_EQUIPMENT"] = "1"
            if args.control:
                env["POWERCOMMSCADA_CONTROL_SIMULATION"] = "1"
            if args.forwarding:
                env["POWERCOMMSCADA_LOOP_FORWARDING"] = "1"
                env["POWERCOMMSCADA_LOOP_EVENTS"] = "1"
            if args.alarms:
                env["POWERCOMMSCADA_LOOP_ALARMS"] = "1"
            if args.reconcile:
                env["POWERCOMMSCADA_LOOP_RECONCILE"] = "1"
            if args.events:
                env["POWERCOMMSCADA_LOOP_EVENTS"] = "1"
                env["POWERCOMMSCADA_TEST_MYSQL_DATABASE"] = "powercommscada_events_acceptance"
                subprocess.run([str(build / "tests/integration/powercommscada_integration_forward_event_delivery")],
                               env=env,check=True,timeout=120)
            env["POWERCOMMSCADA_TEST_MYSQL_DATABASE"] = "powercommscada_loop_browser"
            script = Path(__file__).resolve().parents[1] / "e2e/minimal_loop.cjs"
            subprocess.run([args.node, str(script), str(fixture)], env=env,
                           check=True, timeout=180)
        finally:
            # MySQL may run under an AppArmor profile which rejects signals
            # from this harness. Use the authenticated shutdown command first.
            subprocess.run(client + ["-e", "SHUTDOWN"],
                           stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=10)
            try:
                server.wait(timeout=20)
            except subprocess.TimeoutExpired:
                server.kill()
                server.wait(timeout=10)
    finally:
        if server is None or server.poll() is not None:
            shutil.rmtree(root)
        else:
            # Never unlink a live MySQL datadir: shutdown may still need redo
            # files, and the OS can reject even an owner's termination signal.
            print(f"MySQL PID {server.pid} is still running; preserved {root}", flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", required=True)
    parser.add_argument("--screens", action="store_true", help="Also verify the shipped graphic editor, authorized point selector, draft save, published runtime and inherited scene")
    parser.add_argument("--control", action="store_true", help="Verify explicit managed control simulator, durable command status and shipped runtime UI")
    parser.add_argument("--equipment", action="store_true", help="Verify shipped station/area/manual-equipment editing, durable draft save, publication and live point navigation")
    parser.add_argument("--forwarding", action="store_true", help="Verify shipped center forwarding configuration and real loopback UDP output through publication, replacement and restart")
    parser.add_argument("--alarms", action="store_true", help="Verify draft alarm rules, published point processing, durable transitions, authorization, acknowledgement and stale restart state")
    parser.add_argument("--reconcile", action="store_true", help="Inject failed publication commit and verify authenticated recovery after both processes restart")
    parser.add_argument("--mysqld", default="mysqld")
    parser.add_argument("--mysql", default="mysql")
    parser.add_argument("--node", default="node")
    parser.add_argument("--browser", help="Optional Chromium/Chrome executable")
    parser.add_argument("--events", action="store_true", help="Also run 200-point durable event TLS/MySQL acceptance")
    parser.add_argument("--only-browser", action="store_true",
                        help="Skip the separate Repository regression during development")
    try:
        run(parser.parse_args())
    except (OSError, RuntimeError, subprocess.SubprocessError) as error:
        parser.exit(1, f"Minimal-loop acceptance failed: {error}\n")
