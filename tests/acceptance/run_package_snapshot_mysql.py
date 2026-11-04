#!/usr/bin/env python3
"""Run package-snapshot checks in a new disposable real MySQL 8 instance.

The integration target and SELECT-only capture/independent verification run. The server binds
loopback, uses an empty temporary datadir and is stopped before data removal.
No existing MySQL instance, database or physical device is accessed.
"""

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
import secrets
import socket
import struct
import subprocess
import sys
import tempfile
import time

from installed_runtime import product_environment, resolve_product_executable, validate_product_overrides


CURRENT_SOURCE_SCHEMA = 54
# Migration-version additions are explicit: a count alone cannot detect a
# missing participant replaced by an unrelated or duplicate participant.
PARTICIPANTS_BY_INTRODUCTION = {
    30: frozenset({
        "project.metadata", "project.revisions", "project.channels", "project.logicalPoints",
        "project.nodeRuntimeArtifacts", "project.publicationTasks", "project.forwardingConfiguration",
        "project.forwardingOperations", "equipment.directory", "equipment.operations", "screens.scenes",
        "identity.accounts", "identity.authorization", "identity.systemSubjects", "identity.projectDirectory",
        "identity.administrationAudit", "realtime.pointCheckpoints", "history.samples", "event.inputStreamCheckpoints",
        "event.inputs", "event.consumerCheckpoints", "history.eventSamples", "alarm.rules",
        "alarm.runtimeStates", "alarm.transitions", "alarm.recoveryRecords", "alarm.recoveryAnchors",
        "alarm.recoveryCheckpoints", "control.targets", "control.commands", "control.targetOperations",
    }),
    31: frozenset({"project.packageJobs"}),
    32: frozenset({"project.recoveryGenerations"}),
    33: frozenset({"project.engineeringSetups", "project.engineeringOperations"}),
    36: frozenset({"control.recovery"}),
    37: frozenset({"equipment.pointAssignments", "equipment.scopeSecurity", "equipment.scopePlans", "equipment.scopeOperations"}),
    38: frozenset({"project.calculationConfiguration", "project.calculationOperations"}),
    39: frozenset({"alarm.recoveryObservationStreams", "alarm.recoveryObservations", "alarm.recoveryObservationBoundaries", "alarm.recoveryObservationOperations", "alarm.recoveryObservationInstallations"}),
    40: frozenset({"history.retention"}),
    41: frozenset({"history.calculatedSamples"}),
    43: frozenset({"project.publicationBatches", "project.publicationBatchNodes", "project.publicationBatchOperations"}),
    44: frozenset({"alarm.observationMonoHeads", "alarm.observationMonoBoundaries"}),
    45: frozenset({"history.retentionTasks"}),
    47: frozenset({"project.engineeringInspections"}),
    48: frozenset({"screens.operations"}),
    49: frozenset({"project.engineeringStagingTasks", "project.engineeringStagedRows"}),
    51: frozenset({"report.tasks", "report.chunks", "report.audit"}),
    50: frozenset({"realtime.partitionCheckpoints", "project.runtimeBundles", "project.runtimeBundleBlocks", "project.publicationBundleBindings"}),
    52: frozenset({"forward.credentials", "forward.projectGrants"}),
    53: frozenset({"project.engineeringPointBaselines"}),
    54: frozenset(),
}


def expected_participants(source_version):
    if type(source_version) is not int or not 30 <= source_version <= CURRENT_SOURCE_SCHEMA:
        raise RuntimeError("Unsupported source schema for capture acceptance")
    return frozenset().union(*(ids for version, ids in PARTICIPANTS_BY_INTRODUCTION.items()
                               if version <= source_version))


def validate_capture_report(exported, verified):
    if (exported != verified or exported.get("sourceSchemaVersion") != str(CURRENT_SOURCE_SCHEMA)
            or exported.get("scope") != "instance"):
        raise RuntimeError("Complete instance metadata did not round trip at the current source schema")
    participants = exported.get("participants")
    if not isinstance(participants, list) or any(not isinstance(item, dict) for item in participants):
        raise RuntimeError("Complete instance participant coverage is invalid")
    actual = [item.get("participantId") for item in participants]
    expected = expected_participants(CURRENT_SOURCE_SCHEMA)
    if (any(not isinstance(item, str) for item in actual) or len(actual) != len(expected)
            or set(actual) != expected):
        raise RuntimeError("Complete instance participant coverage did not round trip")


def installation_batches(executable, env):
    manifest_path = Path(__file__).resolve().parents[1] / "integration/package_recovery_installation_cases.json"
    manifest = json.loads(manifest_path.read_text())
    if set(manifest) != {"schemaVersion", "core", "configuration", "configuration_sources", "alarm", "alarm_sources", "control", "control_sources", "control_history", "control_history_late", "control_history_conflicts", "control_history_existing"} or manifest["schemaVersion"] != 4:
        raise RuntimeError("Invalid recovery installation case manifest")
    cases = []
    for group in ("core", "configuration", "configuration_sources", "alarm", "alarm_sources", "control", "control_sources", "control_history", "control_history_late", "control_history_conflicts", "control_history_existing"):
        names = manifest[group]
        if not isinstance(names, list) or not names or any(not isinstance(n, str) or not n.isascii() or not n.isidentifier() for n in names):
            raise RuntimeError("Invalid recovery installation case names")
        cases.extend(names)
    functions = subprocess.check_output([str(executable), "-functions"], env=env, text=True, timeout=10)
    available = [line[:-2] for line in functions.splitlines() if line.endswith("()")]
    if len(cases) != len(set(cases)) or set(cases) != set(available):
        raise RuntimeError("Installation case manifest must cover every QtTest function exactly once")
    return [(group, manifest[group]) for group in ("core", "configuration", "configuration_sources", "alarm", "alarm_sources", "control", "control_sources", "control_history", "control_history_late", "control_history_conflicts", "control_history_existing")]


def run_installation_batches(executable, batches, env):
    for group, cases in batches:
        print("Recovery installation batch: " + group, flush=True)
        subprocess.run([str(executable), *cases], check=True, timeout=300, env=env)


def unsupported_source_capture(artifact, destination, key_hex, source_version=100):
    """Change only authenticated manifest policy in memory, then reseal it.

    The record stream/digests are preserved. This distinguishes source-version
    policy rejection from a bad GCM tag. No plaintext/key is printed or saved.
    """
    if type(source_version) is not int or source_version not in (CURRENT_SOURCE_SCHEMA + 1, 100):
        raise RuntimeError("Version-policy evidence may only claim an unsupported future source")
    from cryptography.hazmat.primitives.ciphers.aead import AESGCM
    with artifact.open("rb") as source:
        sealed = source.read(64 * 1024 * 1024 + 1)
    if not 36 <= len(sealed) <= 64 * 1024 * 1024 or sealed[:8] != b"PCSPKG2\n":
        raise RuntimeError("Version-policy evidence size/header is invalid")
    cipher = AESGCM(bytes.fromhex(key_hex))
    plaintext = cipher.decrypt(sealed[8:20], sealed[20:], sealed[:20])
    offset = 0
    while offset < len(plaintext):
        start = offset
        if len(plaintext) - offset < 7:
            raise RuntimeError("Version-policy frame evidence is truncated")
        kind, id_size, payload_size = struct.unpack_from(">BHI", plaintext, offset)
        offset += 7
        if id_size + payload_size > len(plaintext) - offset:
            raise RuntimeError("Version-policy frame evidence is truncated")
        offset += id_size
        payload = plaintext[offset:offset + payload_size]
        offset += payload_size
        if kind != 2:
            continue
        if id_size or offset != len(plaintext):
            raise RuntimeError("Version-policy manifest evidence is not final")
        manifest = json.loads(payload)
        manifest["sourceSchemaVersion"] = source_version
        changed = json.dumps(manifest, separators=(",", ":"), ensure_ascii=False).encode("utf-8")
        replacement = plaintext[:start] + struct.pack(">BHI", 2, 0, len(changed)) + changed
        header = b"PCSPKG2\n" + secrets.token_bytes(12)
        with destination.open("xb") as target:
            os.fchmod(target.fileno(), 0o600)
            target.write(header + cipher.encrypt(header[8:20], replacement, header))
        return
    raise RuntimeError("Version-policy manifest evidence is missing")


def run(args):
    validate_product_overrides()
    if not args.project_installation_only and not args.storage_transaction_only and not args.snapshot_only:
        try:
            from cryptography.hazmat.primitives.ciphers.aead import AESGCM
            from jsonschema import Draft202012Validator
        except ImportError as error:
            raise RuntimeError("Full capture verification requires cryptography and jsonschema in this Python environment") from error
    binary = Path(args.build_dir).resolve() / "tests/integration/powercommscada_integration_mysql_package_snapshot"
    jobs = Path(args.build_dir).resolve() / "tests/integration/powercommscada_integration_mysql_package_job"
    isolation = Path(args.build_dir).resolve() / "tests/integration/powercommscada_integration_mysql_package_recovery_isolation"
    target = Path(args.build_dir).resolve() / "tests/integration/powercommscada_integration_mysql_package_recovery_target"
    transaction = Path(args.build_dir).resolve() / "tests/integration/powercommscada_integration_mysql_package_recovery_transaction"
    installation = Path(args.build_dir).resolve() / "tests/integration/powercommscada_integration_mysql_package_recovery_installation"
    capture = resolve_product_executable("capture", Path(args.build_dir).resolve() / "server/tools/package-capture/powercommscada-package-capture")
    required = [(binary, "powercommscada_integration_mysql_package_snapshot"),
                (transaction, "powercommscada_integration_mysql_package_recovery_transaction")]
    if args.capture_only:
        required = [(binary, "powercommscada_integration_mysql_package_snapshot"),
                    (capture, "powercommscada-package-capture")]
    elif args.snapshot_only:
        required = [(binary, "powercommscada_integration_mysql_package_snapshot")]
    elif args.project_installation_only:
        required = [(installation, "powercommscada_integration_mysql_package_recovery_installation")]
    elif not args.storage_transaction_only:
        required += [(isolation, "powercommscada_integration_mysql_package_recovery_isolation"),
                     (capture, "powercommscada-package-capture"),
                     (jobs, "powercommscada_integration_mysql_package_job"),
                     (target, "powercommscada_integration_mysql_package_recovery_target"),
                     (installation, "powercommscada_integration_mysql_package_recovery_installation")]
    for executable, target_name in required:
        if not executable.is_file():
            raise RuntimeError(f"Build {target_name} first")
    execution_sources = []
    for executable, target_name in required:
        with executable.open("rb") as stream:
            digest = hashlib.file_digest(stream, "sha256").hexdigest()
        execution_sources.append({"target": target_name, "path": str(executable), "sha256": digest,
                                  "kind": ("packaged-product" if "POWERCOMM_TEST_CAPTURE_EXECUTABLE" in os.environ else "build-product")
                                  if executable == capture else "test-fixture"})
    print("Snapshot execution sources: " + json.dumps(execution_sources, sort_keys=True), flush=True)
    for tool in (args.mysqld, args.mysql):
        if not shutil.which(tool):
            raise RuntimeError(f"Required installed tool missing: {tool}")
    env = {key: value for key, value in os.environ.items()
           if key != "MYSQL_PWD" and not key.startswith("POWERCOMMSCADA_")}
    env.update(POWERCOMMSCADA_TEST_MYSQL_HOST="127.0.0.1",
               POWERCOMMSCADA_TEST_MYSQL_USERNAME="root",
               POWERCOMMSCADA_REQUIRE_QMYSQL="1")
    batches = [] if args.storage_transaction_only or args.snapshot_only or args.capture_only else installation_batches(installation, env)
    if args.installation_group:
        batches = [(group, cases) for group, cases in batches if group == args.installation_group]
    version = subprocess.check_output([args.mysqld, "--version"], text=True,
                                      timeout=10, env=env)
    if "Ver 8." not in version or "MariaDB" in version:
        raise RuntimeError("This regression requires real MySQL 8")
    print(version.strip(), flush=True)
    root = Path(tempfile.mkdtemp(prefix="powercommscada-package-snapshot-"))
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
        database = "powercommscada_package_snapshot_acceptance"
        subprocess.run(client + ["-e", f"CREATE DATABASE {database} CHARACTER SET utf8mb4 COLLATE utf8mb4_0900_as_cs"],
                       check=True, timeout=10, env=env)
        env.update(POWERCOMMSCADA_TEST_MYSQL_DATABASE=database,
                   POWERCOMMSCADA_TEST_MYSQL_PORT=str(port),
                   POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION="1",
                   POWERCOMMSCADA_TEST_RECOVERY_PLAN_REPORT=str(root / "recovery-plan.json"),
                   POWERCOMMSCADA_TEST_ISOLATION_RECEIPT_REPORT=str(root / "isolation-receipt.json"))
        if args.snapshot_only or args.capture_only:
            env["POWERCOMMSCADA_TEST_CAPTURE_RETENTION_LEASE"] = "1"
        if args.project_installation_only:
            run_installation_batches(installation, batches, env)
            print("Focused project installation rehearsal completed; full capture workflow not run", flush=True)
            return
        subprocess.run([str(binary)], check=True, timeout=120, env=env)
        if args.snapshot_only:
            print("Focused snapshot regression completed, including SELECT-only capture and both protected cleanup paths; no restore/install workflow run", flush=True)
            return
        if not args.capture_only:
            subprocess.run([str(transaction)], check=True, timeout=90, env=env)
            if args.storage_transaction_only:
                print("Focused storage transaction regression completed; full isolation/capture workflow not run", flush=True)
                return
            subprocess.run([str(target)], check=True, timeout=120, env=env)
            recovery_schema = Path(__file__).resolve().parents[1] / "contracts/test_recovery_plan.py"
            subprocess.run([sys.executable, str(recovery_schema), "--report", str(root / "recovery-plan.json")],
                           check=True, timeout=30, env=env)
            subprocess.run([str(isolation)], check=True, timeout=180, env=env)
            isolation_schema = Path(__file__).resolve().parents[1] / "contracts/test_recovery_isolation.py"
            subprocess.run([sys.executable, str(isolation_schema), "--response", str(root / "isolation-receipt.json")],
                           check=True, timeout=30, env=env)
            subprocess.run([str(jobs)], check=True, timeout=120, env=env)
            inventory_query = "SELECT JSON_OBJECT('generations',(SELECT COUNT(*) FROM recovery_generations),'chunks',(SELECT COUNT(*) FROM recovery_chunks),'writingGenerations',(SELECT COUNT(*) FROM recovery_generations WHERE generation_state='writing'),'sealedGenerations',(SELECT COUNT(*) FROM recovery_generations WHERE generation_state='sealed'),'cancelledGenerations',(SELECT COUNT(*) FROM recovery_generations WHERE generation_state='cancelled'),'interruptedGenerations',(SELECT COUNT(*) FROM recovery_generations WHERE generation_state='interrupted'),'jobs',(SELECT COUNT(*) FROM package_jobs),'audits',(SELECT COUNT(*) FROM iam_administration_audit),'rawEvents',(SELECT COUNT(*) FROM event_inputs))"
            inventory = json.loads(subprocess.check_output(client + ["--database", database, "-N", "-B", "-e", inventory_query],
                                                           text=True, timeout=10, env=env))
            # Three additional sealed generations exercise stored-source reopening,
            # authenticated planning, and a real >16 MiB / >16-chunk original.
            if inventory["generations"] != 13 or inventory["writingGenerations"] != 0 or inventory["sealedGenerations"] != 5:
                raise RuntimeError("Durable isolation inventory does not match the closed lifecycle fixture")
            print("SQL isolation inventory: " + json.dumps(inventory, sort_keys=True), flush=True)
        password = secrets.token_hex(24)
        subprocess.run(client, input=(
            "CREATE USER 'capture_reader'@'127.0.0.1' IDENTIFIED BY '" + password + "';\n"
            f"GRANT SELECT ON {database}.* TO 'capture_reader'@'127.0.0.1';\n"),
            text=True, check=True, stdout=subprocess.DEVNULL, timeout=10, env=env)
        capture_env = dict(product_environment("capture", capture, env), POWERCOMMSCADA_CAPTURE_KEY=secrets.token_hex(32),
                           POWERCOMMSCADA_CAPTURE_DB_PASSWORD=password)
        artifact = root / "instance.pcspkg"
        exported = json.loads(subprocess.check_output([str(capture), "export", "--port", str(port),
            "--database", database, "--username", "capture_reader", "--output", str(artifact),
            "--source-deployment", "snapshot-source", "--source-identity-domain", "snapshot-identity",
            "--key-reference", "test:ephemeral-key"], env=capture_env, text=True, timeout=120))
        verified = json.loads(subprocess.check_output([str(capture), "verify", "--input", str(artifact)],
            env=capture_env, text=True, timeout=120))
        validate_capture_report(exported, verified)
        if exported["accountCount"] != "4" or exported["projectCount"] != 2:
            raise RuntimeError("Capture lost the committed global account or a project")
        if not args.capture_only and not any(item["participantId"] == "project.packageJobs" and int(item["recordCount"]) > 0
                   for item in exported["participants"]):
            raise RuntimeError("Capture lost archived package-job metadata")
        if not args.capture_only and not any(item["participantId"] == "project.recoveryGenerations" and int(item["recordCount"]) > 0
                   for item in exported["participants"]):
            raise RuntimeError("Capture lost encrypted recovery generation/header/chunk archives")
        schema_check = Path(__file__).resolve().parents[1] / "contracts/test_package_v2.py"
        subprocess.run([sys.executable, str(schema_check), "--capture", str(artifact)],
                       env=capture_env, check=True, timeout=30)
        for source_version in (CURRENT_SOURCE_SCHEMA + 1, 100):
            unsupported = root / f"unsupported-source-{source_version}.pcspkg"
            unsupported_source_capture(artifact, unsupported, capture_env["POWERCOMMSCADA_CAPTURE_KEY"], source_version)
            refused = subprocess.run([str(capture), "verify", "--input", str(unsupported)],
                                     env=capture_env, text=True, capture_output=True, timeout=30)
            if (refused.returncode != 2 or refused.stdout.strip()
                    or refused.stderr.strip() != "Package capture failed: CAPTURE_SOURCE_SCHEMA_UNSUPPORTED"):
                raise RuntimeError("Authenticated unknown source schema was not safely rejected")
        print(f"Authenticated source-version policy: source{CURRENT_SOURCE_SCHEMA} accepted with exactly {len(expected_participants(CURRENT_SOURCE_SCHEMA))} participants; source{CURRENT_SOURCE_SCHEMA + 1}/100 rejected before report", flush=True)
        print("SELECT-only capture / native verification: " + json.dumps(exported, sort_keys=True), flush=True)
        if args.capture_only:
            print("Archive-only capture acceptance: " + json.dumps({
                "sourceSchemaVersion": CURRENT_SOURCE_SCHEMA, "participantCount": len(expected_participants(CURRENT_SOURCE_SCHEMA)),
                "captureVerified": True, "restoreEligible": False, "activationEligible": False,
                "restoreInstallationRun": False, "releaseEligible": False}, sort_keys=True), flush=True)
        else:
            run_installation_batches(installation, batches, env)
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
            print("Disposable snapshot cleanup: " + json.dumps({"mysqlStopped": True,
                  "temporaryDataAndSecretsRemoved": not root.exists()}, sort_keys=True), flush=True)
        else:
            raise RuntimeError(f"MySQL PID {server.pid} is still running; preserved {root}")


def argument_parser():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", required=True)
    parser.add_argument("--mysqld", default="mysqld")
    parser.add_argument("--mysql", default="mysql")
    focus = parser.add_mutually_exclusive_group()
    focus.add_argument("--capture-only", action="store_true",
                       help="Verify source45 archive capture, SELECT-only cleanup protection, independent readback and future-version rejection; do not run restore/isolation/installation workflows or grant restore eligibility")
    focus.add_argument("--snapshot-only", action="store_true",
                       help="Run the real snapshot fixture including SELECT-only capture/cleanup-lock/disconnect cases; skip independent restore and installation workflows")
    focus.add_argument("--storage-transaction-only", action="store_true",
                        help="Initialize the disposable snapshot fixture and test only the storage transaction; skip the full restore/capture workflow")
    focus.add_argument("--project-installation-only", action="store_true",
                       help="Test typed project installation and mandatory rollback in its own disposable database")
    parser.add_argument("--installation-group", choices=("core", "configuration", "configuration_sources", "alarm", "alarm_sources", "control", "control_sources", "control_history", "control_history_late", "control_history_conflicts", "control_history_existing"),
                        help="Select one installation batch with --project-installation-only")
    return parser


if __name__ == "__main__":
    parser = argument_parser()
    try:
        args = parser.parse_args()
        if args.installation_group and not args.project_installation_only:
            parser.error("--installation-group requires --project-installation-only")
        run(args)
    except (OSError, RuntimeError, subprocess.SubprocessError) as error:
        parser.exit(1, f"Package snapshot regression failed: {error}\n")
