#!/usr/bin/env python3
"""Run real MySQL repositories and the browser/Forward loop in disposable databases.

Linux development acceptance only. Uses installed MySQL 8 binaries, never a
running system database. All listeners bind loopback; temporary data is deleted
after the processes stop. Dependencies and commands are documented in README.md.
"""
import argparse
import json
import os
from pathlib import Path
import shutil
import secrets
import socket
import subprocess
import tempfile
import time


def run(args):
    cad_enabled = getattr(args, "cad", False)
    capture_enabled = getattr(args, "package_capture", False)
    scope_enabled = getattr(args, "equipment_scope", False)
    commit_fault = getattr(args, "scope_commit_fault", None)
    if commit_fault and (not scope_enabled or args.reconcile):
        raise RuntimeError("COMMIT fault requires --equipment-scope and a separate run without --reconcile")
    if scope_enabled:
        args.equipment = True
        args.forwarding = True
    if getattr(args, "project_templates", False):
        args.equipment = True
    if getattr(args, "calculations", False):
        args.equipment = True
        args.forwarding = True
    build = Path(args.build_dir).resolve()
    probe = build / "tests/integration/powercommscada_integration_mysql_probe"
    fixture = build / "tests/integration/powercommscada_minimal_loop_fixture"
    capture = build / "server/persistence/adapters/mysql/powercommscada-package-capture"
    if not fixture.is_file() or (not args.only_browser and not probe.is_file()):
        raise RuntimeError("Build the MySQL probe and minimal-loop fixture targets first")
    if capture_enabled and not capture.is_file():
        raise RuntimeError("Build powercommscada-package-capture first")
    for tool in (args.mysqld, args.mysql, args.node, "openssl"):
        if not shutil.which(tool):
            raise RuntimeError(f"Required executable is unavailable: {tool}")
    version = subprocess.check_output([args.mysqld, "--version"], text=True)
    if "Ver 8." not in version or "MariaDB" in version:
        raise RuntimeError("This acceptance requires MySQL 8; compatible databases are not substitutes")
    print(version.strip(), flush=True)
    root = Path(tempfile.mkdtemp(prefix="powercommscada-loop-"))
    server = None
    commit_proxy = None
    try:
        data = root / "data"
        data.mkdir()
        with (root / "initialize.log").open("w") as output:
            subprocess.run([args.mysqld, "--no-defaults", "--initialize-insecure",
                            f"--datadir={data}"], check=True, stdout=output,
                           stderr=subprocess.STDOUT, timeout=180)
        with socket.socket() as reservation:
            reservation.bind(("127.0.0.1", 0))
            port = reservation.getsockname()[1]
        server = subprocess.Popen([
            args.mysqld, "--no-defaults", f"--datadir={data}",
            "--bind-address=127.0.0.1", f"--port={port}", "--mysqlx=0",
            f"--socket={root}/mysql.sock", f"--pid-file={root}/mysql.pid",
            f"--log-error={root}/mysql.log", *(["--skip-ssl"] if commit_fault else [])], stdout=subprocess.DEVNULL,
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
            if args.screens or cad_enabled:
                env["POWERCOMMSCADA_LOOP_SCREENS"] = "1"
            if cad_enabled:
                env["POWERCOMMSCADA_LOOP_CAD"] = "1"
            if args.equipment:
                env["POWERCOMMSCADA_LOOP_EQUIPMENT"] = "1"
            if getattr(args, "project_templates", False):
                env["POWERCOMMSCADA_LOOP_PROJECT_TEMPLATES"] = "1"
            if getattr(args, "calculations", False):
                env["POWERCOMMSCADA_LOOP_CALCULATIONS"] = "1"
                env["POWERCOMMSCADA_LOOP_LIFETIME_MS"] = "360000"
            if args.observation_mono:
                env["POWERCOMMSCADA_LOOP_OBSERVATION_MONO"] = "1"
                env["POWERCOMMSCADA_LOOP_LIFETIME_MS"] = "360000"
            if args.history_governance:
                env["POWERCOMMSCADA_LOOP_HISTORY_GOVERNANCE"] = "1"
                env["POWERCOMMSCADA_LOOP_LIFETIME_MS"] = "360000"
            if scope_enabled:
                env["POWERCOMMSCADA_LOOP_EQUIPMENT_SCOPE"] = "1"
            if commit_fault:
                from mysql_commit_proxy import ScopeCommitProxy
                destination = Path(args.scope_commit_evidence).resolve()
                if destination.exists():
                    raise RuntimeError("COMMIT fault evidence already exists; use a new output path")
                commit_proxy = ScopeCommitProxy(port, commit_fault, destination, installation=1)
                env.update(POWERCOMMSCADA_SCOPE_COMMIT_FAULT=commit_fault,
                           POWERCOMMSCADA_SCOPE_COMMIT_PROXY_PORT=str(commit_proxy.port),
                           POWERCOMMSCADA_SCOPE_COMMIT_EVIDENCE=str(destination))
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
                           check=True, timeout=360 if getattr(args, "calculations", False) or args.observation_mono or args.history_governance else 300 if scope_enabled or getattr(args, "project_templates", False) else 180)
            if commit_fault:
                result = json.loads(Path(args.scope_commit_evidence).read_text())
                if not result.get("faultFired") or result.get("acknowledgementDelivered"):
                    raise RuntimeError("Selected scope COMMIT fault did not fire")
                if result.get("serverCommitAcknowledged") != (commit_fault == "after_commit"):
                    raise RuntimeError("COMMIT fault did not prove the selected transaction outcome")
            if capture_enabled:
                # This new account is confined to the disposable database and
                # has no write privilege. Neither secret appears in argv/logs.
                password = secrets.token_hex(24)
                subprocess.run(client, input=(
                    "CREATE USER 'capture_reader'@'127.0.0.1' IDENTIFIED BY '" + password + "';\n"
                    "GRANT SELECT ON powercommscada_loop_browser.* TO 'capture_reader'@'127.0.0.1';\n"),
                    text=True, check=True, stdout=subprocess.DEVNULL, timeout=10)
                if commit_fault:
                    # The classic-protocol fault fixture disables TLS only for
                    # this disposable MySQL. Warm the caching_sha2_password
                    # cache through its native RSA authentication path so the
                    # capture SDK can use normal fast authentication. The
                    # password is confined to this child environment, not argv.
                    subprocess.run([args.mysql, "--no-defaults", "--protocol=TCP",
                        "--host=127.0.0.1", f"--port={port}", "--user=capture_reader",
                        "--get-server-public-key", "--execute=SELECT 1"],
                        env={**env, "MYSQL_PWD": password}, check=True,
                        stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=10)
                capture_env = {key: value for key, value in env.items()
                               if not key.startswith("POWERCOMMSCADA_CAPTURE_")}
                capture_env.update(POWERCOMMSCADA_CAPTURE_KEY=secrets.token_hex(32),
                                   POWERCOMMSCADA_CAPTURE_DB_PASSWORD=password)
                artifact = root / "instance.pcspkg"
                command = [str(capture), "export", "--port", str(port),
                    "--database", "powercommscada_loop_browser", "--username", "capture_reader",
                    "--output", str(artifact), "--source-deployment", "loop-source",
                    "--source-identity-domain", "loop-identity", "--key-reference", "test:ephemeral-key"]
                output = subprocess.check_output(command, env=capture_env, text=True, timeout=120)
                exported = json.loads(output)
                verified = json.loads(subprocess.check_output([str(capture), "verify", "--input", str(artifact)],
                    env=capture_env, text=True, timeout=120))
                source_schema = int(exported["sourceSchemaVersion"])
                expected_participants = 55 if source_schema >= 45 else 54 if source_schema >= 44 else 52 if source_schema >= 43 else 49 if source_schema >= 41 else 48 if source_schema >= 40 else 47 if source_schema >= 39 else 42 if source_schema >= 38 else 40 if source_schema >= 37 else 36 if source_schema >= 36 else 35 if source_schema >= 33 else 33 if source_schema >= 32 else 32 if source_schema >= 31 else 31
                if exported != verified or exported["scope"] != "instance" or len(exported["participants"]) != expected_participants:
                    raise RuntimeError("Full-instance capture metadata/coverage did not round trip")
                counts = {p["participantId"]: int(p["recordCount"]) for p in exported["participants"]}
                print("Encrypted full-instance capture: " + output.strip(), flush=True)
                required = ["project.metadata", "project.revisions", "project.channels", "project.logicalPoints",
                            "identity.accounts", "identity.authorization", "realtime.pointCheckpoints"]
                required.append("history.eventSamples" if env.get("POWERCOMMSCADA_LOOP_EVENTS") == "1"
                                else "history.samples")
                if args.screens or cad_enabled:
                    required.append("screens.scenes")
                if args.equipment:
                    required.append("equipment.directory")
                if getattr(args, "project_templates", False):
                    required.extend(["equipment.operations", "alarm.rules"])
                if scope_enabled:
                    required.extend(["equipment.pointAssignments", "equipment.scopeSecurity",
                                     "equipment.scopePlans", "equipment.scopeOperations"])
                if args.forwarding:
                    required.extend(["project.forwardingConfiguration", "event.inputs", "event.inputStreamCheckpoints"])
                if args.alarms:
                    required.extend(["alarm.rules", "alarm.runtimeStates", "alarm.transitions",
                                     "alarm.recoveryAnchors", "alarm.recoveryCheckpoints"])
                if args.observation_mono:
                    required.extend(["alarm.rules", "alarm.runtimeStates", "alarm.transitions",
                                     "alarm.observationMonoHeads", "alarm.observationMonoBoundaries",
                                     "alarm.recoveryObservationStreams", "alarm.recoveryObservations",
                                     "alarm.recoveryObservationOperations", "alarm.recoveryObservationInstallations"])
                if args.control:
                    required.append("control.commands")
                missing = [p for p in required if counts.get(p, 0) == 0]
                if missing:
                    raise RuntimeError("Expected populated participant was missing from full capture: " + ", ".join(missing))
                capture_env.pop("POWERCOMMSCADA_CAPTURE_KEY", None)
                capture_env.pop("POWERCOMMSCADA_CAPTURE_DB_PASSWORD", None)
        finally:
            if commit_proxy:
                commit_proxy.close()
            # MySQL may run under an AppArmor profile which rejects signals
            # from this harness. Use the authenticated shutdown command first.
            subprocess.run(client + ["-e", "SHUTDOWN"],
                           stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=10)
            try:
                server.wait(timeout=90)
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
    parser.add_argument("--cad", action="store_true", help="Also verify the shipped Qt module Worker, DXF parsing and generated scene MySQL draft; implies --screens")
    parser.add_argument("--package-capture", action="store_true", help="Capture the populated disposable instance using a SELECT-only account and authenticate/count all participants; does not restore")
    parser.add_argument("--control", action="store_true", help="Verify explicit managed control simulator, durable command status and shipped runtime UI")
    parser.add_argument("--equipment", action="store_true", help="Verify shipped station/area/manual-equipment editing, durable draft save, publication and live point navigation")
    parser.add_argument("--project-templates", action="store_true", help="Verify immutable project template creation, atomic policy adoption, upgrade and published live equipment through the formal browser; implies --equipment")
    parser.add_argument("--calculations", action="store_true", help="Verify two separately authenticated Forward inputs, typed center calculation, aggregate publication, history/alarm and real native derived UDP output; implies --equipment --forwarding")
    parser.add_argument("--observation-mono", action="store_true", help="Verify explicit monotonic alarm timing, durable Forward observations during center outage, isolated reconstruction and same-operation installation through the shipped browser")
    parser.add_argument("--history-governance", action="store_true", help="Verify real point/SOE snapshot exports, aggregate queries and explicit protected retention task controls in the shipped browser")
    parser.add_argument("--equipment-scope", action="store_true", help="Verify real ancestor-only users, primary ownership, scope plans, response-loss receipts and scope/WS/history invalidation; implies --equipment and --forwarding")
    parser.add_argument("--scope-commit-fault", choices=("before_commit", "after_commit"),
                        help="Test-only loopback SQL COMMIT loss; requires --equipment-scope, runs separately from --reconcile")
    parser.add_argument("--scope-commit-evidence", default=".build/equipment-scope-evidence/commit-fault.json",
                        help="Fresh output path for secret-free COMMIT fault evidence")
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
