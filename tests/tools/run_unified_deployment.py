#!/usr/bin/env python3
"""Exercise a unified development package using fresh user-mode deployments.

Owns every temporary process, MySQL 8 database, loopback port and credential.
Never selects a host database or field device. Systemd and Windows are not tested.
"""
from __future__ import annotations

import argparse
from contextlib import contextmanager, nullcontext
from datetime import datetime, timezone
import hashlib
import http.client
import importlib.util
import json
import os
from pathlib import Path
import re
import secrets
import shutil
import signal
import socket
import subprocess
import struct
import sys
import tempfile
import time

ROOT = Path(__file__).resolve().parents[2]
sys.dont_write_bytecode = True
sys.path.insert(0, str(ROOT / "packaging/product"))
import package as delivery_package
import runtime as delivery_runtime

SCHEMA_VERSION = 45
PARTICIPANT_COUNT = 55
INVENTORY_TABLE_COUNT = 81
# A separate disposable database/process tree is created by each invocation.
# In particular, no control mode or history source shares an invocation.
LOOP_CASES = (
    ("auxiliary-scope", "minimal", ("--equipment-scope", "--screens", "--forwarding", "--alarms", "--reconcile"), "POWERCOMMSCADA_EQUIPMENT_SCOPE_ARTIFACT_DIR", "evidence.json"),
    ("central-baseline", "minimal", ("--forwarding", "--alarms", "--reconcile"), None, None),
    ("template-lifecycle", "minimal", ("--project-templates", "--package-capture"), "POWERCOMMSCADA_PROJECT_TEMPLATE_ARTIFACT_DIR", "result.json"),
    ("center-calculation", "minimal", ("--calculations", "--package-capture"), "POWERCOMMSCADA_CALCULATION_ARTIFACT_DIR", "result.json"),
    ("observation-mono", "minimal", ("--observation-mono", "--package-capture"), "POWERCOMMSCADA_OBSERVATION_MONO_ARTIFACT_DIR", "result.json"),
    ("history-realtime", "minimal", ("--history-governance", "--package-capture"), "POWERCOMMSCADA_HISTORY_GOVERNANCE_ARTIFACT_DIR", "result.json"),
    ("history-events", "minimal", ("--history-governance", "--forwarding", "--package-capture"), "POWERCOMMSCADA_HISTORY_GOVERNANCE_ARTIFACT_DIR", "result.json"),
    ("control-manual", "control", ("--protocol-scenes",), "POWERCOMMSCADA_CONTROL_ARTIFACT_DIR", "evidence.json"),
    ("control-automatic", "control", ("--protocol-automatic",), "POWERCOMMSCADA_CONTROL_ARTIFACT_DIR", "evidence.json"),
    ("control-release", "control", ("--protocol-release",), "POWERCOMMSCADA_CONTROL_ARTIFACT_DIR", "evidence.json"),
)
REQUIRED_CASES = ("four-role-installation", "scope-lease") + tuple(row[0] for row in LOOP_CASES) + ("fire-monitoring", "specialized-monitoring")


def parse_cases(value):
    names = value.split(",")
    if not names or any(not name or name.strip() != name for name in names):
        raise argparse.ArgumentTypeError("--cases requires nonempty comma-separated case names without whitespace")
    unknown = sorted(set(names) - set(REQUIRED_CASES))
    if unknown:
        raise argparse.ArgumentTypeError("Unknown acceptance cases: " + ", ".join(unknown))
    if len(set(names)) != len(names):
        raise argparse.ArgumentTypeError("Each --cases case may be selected only once")
    requested = set(names) | {"four-role-installation"}
    return tuple(name for name in REQUIRED_CASES if name in requested)


def sha256_file(path):
    digest = hashlib.sha256()
    with Path(path).open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def migration_inventory():
    """Use the adapter's registered versioned SQL, not a count-only allowlist."""
    source = ROOT / "server/persistence/adapters/mysql/src/MySqlMigrations.cpp"
    names = sorted(set(re.findall(r'([0-9]{4}[^"/]*\.sql)', source.read_text())))
    if not names or max(int(name[:4]) for name in names) != SCHEMA_VERSION:
        raise RuntimeError("Update the acceptance contract explicitly when registered migrations change")
    tables = {"powercommscada_schema_migrations", "powercommscada_schema_migration_runs"}
    files = {str(source.relative_to(ROOT)): sha256_file(source)}
    for name in names:
        path = ROOT / "server/persistence/migrations/mysql" / name
        files[str(path.relative_to(ROOT))] = sha256_file(path)
        tables.update(re.findall(r"CREATE\s+TABLE\s+(?:IF\s+NOT\s+EXISTS\s+)?`?([a-z_]+)`?", path.read_text(), re.I))
    adapter = ROOT / "server/persistence/adapters/mysql/src/InstanceStoragePrivate.h"
    body = adapter.read_text().split("static const QStringList tables{", 1)[1].split("};", 1)[0]
    declared = re.findall(r'"([a-z_]+)"', body)
    if len(declared) != INVENTORY_TABLE_COUNT or len(set(declared)) != len(declared) or set(declared) != tables:
        raise RuntimeError("Registered migration tables and the closed instance inventory disagree")
    files[str(adapter.relative_to(ROOT))] = sha256_file(adapter)
    return sorted(tables), files


def case_command(case, args):
    name, runner, flags, _, _ = case
    command = [sys.executable, ROOT / "tests/tools" / ("run_control_loop.py" if runner == "control" else "run_minimal_loop.py"),
               "--build-dir", args.build_dir, "--browser", args.browser]
    if runner == "minimal":
        command.append("--only-browser")
    return command + list(flags)


def required_cases_passed(report):
    cases = report.get("cases", {})
    return set(cases) == set(REQUIRED_CASES) and all(cases[name].get("status") == "passed" for name in REQUIRED_CASES)


def selected_cases_passed(report):
    selected, cases = report.get("selectedCases", []), report.get("cases", {})
    return (bool(selected) and "four-role-installation" in selected and len(set(selected)) == len(selected)
            and set(selected) <= set(REQUIRED_CASES)
            and all(cases.get(name, {}).get("status") == "passed" for name in selected))


def result_exit_code(report, *, partial=False):
    if not report.get("cleanupCompleted") or report.get("failure"):
        return 1
    if partial:
        return 0 if selected_cases_passed(report) else 1
    return 0 if required_cases_passed(report) and report.get("complete") is True else 1


def fingerprint_drift(report):
    expected = {str(ROOT / name): value for name, value in report.get("acceptanceInputsSha256", {}).items()}
    expected.update(report.get("acceptanceBinariesSha256", {}))
    if report.get("packageSha256"):
        expected[report["package"]] = report["packageSha256"]
    changed = []
    for name, digest in expected.items():
        try:
            actual = sha256_file(name)
        except OSError:
            actual = None
        if actual != digest:
            changed.append({"path": name, "expectedSha256": digest, "actualSha256": actual})
    return changed


class Acceptance:
    def __init__(self, args):
        self.args = args
        self.selected_cases = tuple(getattr(args, "cases", None) or REQUIRED_CASES)
        if args.skip_browser:
            self.selected_cases = ("four-role-installation",)
        if args.output_dir:
            self.output = Path(args.output_dir).resolve()
            self.output.mkdir(parents=True, mode=0o700, exist_ok=False)
        else:
            self.output = Path(tempfile.mkdtemp(prefix="powercomm-deployment-evidence-"))
        self.output.chmod(0o700)
        self.work = Path(tempfile.mkdtemp(prefix="pcdeploy-"))
        self.secret_values = set()
        self.installations = {}
        self.active_case = None
        self.demo_states = []
        self.sequence = 0
        self.clean_env = {key: value for key, value in os.environ.items()
                          if not key.startswith("POWERCOMM") and key not in {"MYSQL_PWD", "NOTIFY_SOCKET"}}
        self.report = {"schemaVersion": 1, "purpose": "unified-development-deployment-acceptance",
                       "startedAtUtc": datetime.now(timezone.utc).isoformat(),
                       "package": str(Path(args.package).resolve()), "checks": [], "roles": {},
                       "browserSkipped": bool(args.skip_browser), "passed": False, "complete": False,
                       "selectedCases": list(self.selected_cases), "partialRun": set(self.selected_cases) != set(REQUIRED_CASES),
                       "selectionMode": "skip-browser" if args.skip_browser else "explicit" if getattr(args, "cases", None) is not None else "all",
                       "cases": {name: {"required": True, "status": "pending" if name in self.selected_cases else "not_selected"}
                                 for name in REQUIRED_CASES},
                       "notValidated": ["Windows deployment", "KingbaseES/DM real database and nine migration combinations",
                           "real systemd service control", "field devices", "target capacity and 72-hour stability",
                           "full-instance live restore and separate activation", "MMS/central-calculation/cross-node complete offline recovery"]}
        self.flush()

    def flush(self):
        path = self.output / "result.json"
        path.write_text(json.dumps(self.report, ensure_ascii=False, indent=2) + "\n")
        path.chmod(0o600)

    def secret(self, size=24):
        value = secrets.token_hex(size)
        self.secret_values.add(value)
        return value

    def scrub(self, path):
        if not path.is_file():
            return
        text = path.read_text(errors="replace")
        for value in sorted(self.secret_values, key=len, reverse=True):
            text = text.replace(value, "<ephemeral-secret>")
        path.write_text(text)
        path.chmod(0o600)

    def command(self, label, command, *, env=None, input_text=None, timeout=120, check=True, capture_stdout=False):
        self.sequence += 1
        directory = self.output / "cases" / self.active_case if self.active_case else self.output
        directory.mkdir(parents=True, mode=0o700, exist_ok=True)
        log = directory / f"{self.sequence:02d}-{label}.log"
        entry = {"check": label, "command": [str(part) for part in command], "log": str(log.relative_to(self.output))}
        stdout_path = log.with_name(log.stem + ".stdout.log") if capture_stdout else None
        if stdout_path:
            entry["stdoutLog"] = str(stdout_path.relative_to(self.output))
        if self.active_case:
            entry["case"] = self.active_case
        print(f"Running {label}; log: {log}", flush=True)
        with log.open("w") as output, (stdout_path.open("w") if stdout_path else nullcontext(None)) as stdout:
            log.chmod(0o600)
            if stdout_path:
                stdout_path.chmod(0o600)
            process = subprocess.Popen([str(part) for part in command], cwd=ROOT,
                                       env=env or self.clean_env, stdin=subprocess.PIPE if input_text is not None else subprocess.DEVNULL,
                                       stdout=stdout or output, stderr=output if stdout else subprocess.STDOUT, text=True, start_new_session=True)
            try:
                process.communicate(input=input_text, timeout=timeout)
                entry["exitCode"] = process.returncode
            except subprocess.TimeoutExpired:
                os.killpg(process.pid, signal.SIGINT)
                try:
                    process.wait(timeout=30)
                except subprocess.TimeoutExpired:
                    os.killpg(process.pid, signal.SIGKILL)
                    process.wait(timeout=10)
                entry.update(exitCode=124, timedOut=True)
        self.scrub(log)
        if stdout_path:
            if stdout_path.stat().st_size > 16 * 1024 * 1024:
                entry["stdoutLimitExceeded"] = True
                entry["exitCode"] = entry["exitCode"] or 125
            else:
                self.scrub(stdout_path)
        self.report["checks"].append(entry)
        self.flush()
        if check and entry["exitCode"]:
            raise RuntimeError(label + " failed; inspect protected log " + log.name)
        if entry.get("stdoutLimitExceeded"):
            raise RuntimeError(label + " exceeded the explicit 16 MiB stdout evidence budget")
        return (stdout_path or log).read_text(errors="replace"), entry["exitCode"]

    @contextmanager
    def case(self, name, *, programs=None):
        if name not in self.selected_cases:
            raise RuntimeError("Attempted to execute an unselected acceptance case: " + name)
        directory = self.output / "cases" / name
        directory.mkdir(parents=True, mode=0o700, exist_ok=False)
        record = self.report["cases"][name]
        record.update(status="running", startedAtUtc=datetime.now(timezone.utc).isoformat(),
                      evidenceDirectory=str(directory.relative_to(self.output)))
        if programs:
            record["programs"] = programs
        self.active_case = name
        self.flush()
        try:
            yield directory
            record["status"] = "passed"
        except BaseException:
            record["status"] = "failed"
            raise
        finally:
            record["finishedAtUtc"] = datetime.now(timezone.utc).isoformat()
            self.active_case = None
            self.flush()

    def installed_environment(self, scada_key="auxiliary-combined", forward_key="auxiliary-combined"):
        scada = self.installations[scada_key][1]
        forward = self.installations[forward_key][1]
        paths = {"SCADA": scada / "bin/powercomm-scada-launch", "FORWARD": forward / "bin/powercomm-launch",
                 "MIGRATE": scada / "bin/powercommscada-migrate-mysql", "CAPTURE": scada / "bin/powercommscada-package-capture"}
        # Validate all explicit paths before any child can initialize MySQL.
        for name, path in paths.items():
            if not path.is_absolute() or not path.is_file() or not os.access(path, os.X_OK):
                raise RuntimeError(f"Required installed {name} executable is missing: {path}")
        env = dict(self.clean_env)
        env.pop("LD_LIBRARY_PATH", None)
        env["QT_PLUGIN_PATH"] = str(scada / "plugins")
        env["POWERCOMMSCADA_BROWSER"] = str(self.args.browser)
        # Standalone monitoring scripts live beside (not inside) the existing
        # E2E npm workspace; select its locked browser dependency explicitly.
        env["NODE_PATH"] = str(ROOT / "tests/e2e/node_modules")
        env.update({"POWERCOMM_TEST_" + name + "_EXECUTABLE": str(path) for name, path in paths.items()})
        programs = {name.lower(): {"path": str(path), "sha256": sha256_file(path), "role": "installed-product"}
                    for name, path in paths.items()}
        for name, path in (("scadaBinary", scada / "bin/powercommscada-server"),
                           ("forwardBinary", forward / "bin/powercomm-forwarderd")):
            if not path.is_file():
                raise RuntimeError(f"Required installed product binary is missing: {path}")
            programs[name] = {"path": str(path), "sha256": sha256_file(path), "role": "installed-product"}
        return env, programs

    def validate_schema(self, manifest_path, label):
        candidate = ROOT / ".build/package-contract-python/bin/python"
        python = str(candidate) if candidate.is_file() else sys.executable
        script = ("import json,sys; import jsonschema; "
                  "s=json.load(open(sys.argv[1])); m=json.load(open(sys.argv[2])); "
                  "v=jsonschema.validators.validator_for(s); v.check_schema(s); v(s).validate(m); "
                  "print('Deployment manifest schema validated')")
        self.command(label, [python, "-c", script,
                            ROOT / "contracts/deployment/v2/manifest.schema.json", manifest_path])

    def install(self, scenario, role):
        key = scenario + "-" + role
        base = self.work / key
        base.mkdir(mode=0o700)
        command = [sys.executable, ROOT / "packaging/product/deploy.py", "install", "--package", self.args.package,
                   "--scenario", scenario, "--role", role, "--mode", "user", "--prefix", base / "prefix",
                   "--config-dir", base / "config", "--data-dir", base / "data"]
        output, _ = self.command(key + "-install", command, timeout=240, capture_stdout=True)
        record = json.loads(output)
        release = (Path(record["prefix"]) / "current").resolve()
        self.installations[key] = (record, release)
        self.validate_schema(release / "manifest.json", key + "-schema")
        manifest = delivery_package.verify_package(release)
        assert manifest["sourceManifestSha256"] == self.report["sourceManifestSha256"], "Selected installation came from a different source manifest"
        inventory = set(manifest["files"])
        if record["components"] == ["Forward"]:
            assert not any(name.startswith(("bin/powercommscada-", "share/powercommscada/"))
                           or "libqsqlmysql" in name or "libmysqlclient" in name or "libmariadb" in name for name in inventory)
            assert not (Path(record["configDir"]) / "scada").exists()
        if record["components"] == ["Scada"]:
            assert not any(name.startswith("web/") or name in {"bin/powercomm-forwarderd", "bin/powercomm-launch"}
                           or "libqsqlite" in name for name in inventory)
            assert not (Path(record["configDir"]) / "forward").exists()
        status = self.cli(key, "status")
        assert all(not item["processRunning"] for item in status["components"].values())
        self.report["roles"][key] = {"installedComponents": record["components"],
                                     "installDidNotStartServices": True, "selectedManifestValidated": True,
                                     "selectedManifestSha256": hashlib.sha256((release / "manifest.json").read_bytes()).hexdigest(),
                                     "sourceManifestSha256": manifest["sourceManifestSha256"],
                                     "runtimeLifecyclePassed": False}
        self.flush()
        if "Scada" in record["components"]:
            self.expect_start_rejected(key, "unresolvedSecretsRejected")
        return record, release

    def expect_start_rejected(self, key, evidence):
        result = self.cli(key, "start", check=False)
        assert result is None, "Unready deployment was incorrectly accepted"
        status = self.cli(key, "status")
        assert all(not row["processRunning"] and not row["processReady"]
                   for row in status["components"].values()), "Failed startup was incorrectly reported ready"
        self.stopped(key)  # Explicitly clear any interrupted-start journal.
        self.report["roles"][key][evidence] = True
        self.flush()

    def cli(self, key, action, *, check=True):
        record, release = self.installations[key]
        controller = release / "share/powercomm/product/deploy.py"
        output, code = self.command(key + "-" + action,
                                    [sys.executable, controller, action, "--prefix", record["prefix"]],
                                    timeout=100, check=check, capture_stdout=True)
        return json.loads(output) if code == 0 else None

    def running(self, key, *, pending=False):
        status = self.cli(key, "status")
        assert all(item["processRunning"] and item["processReady"] for item in status["components"].values()), status
        if pending:
            assert status["components"]["Forward"]["businessState"] == "pending-first-activation", status
        return status

    def stopped(self, key):
        status = self.cli(key, "stop")
        assert all(not item["processRunning"] for item in status["components"].values()), status

    def lifecycle(self, key, *, pending=False):
        self.cli(key, "start")
        self.running(key, pending=pending)
        self.stopped(key)
        self.cli(key, "start")
        self.running(key, pending=pending)
        self.stopped(key)
        self.report["roles"][key]["runtimeLifecyclePassed"] = True
        self.report["roles"][key]["pendingFirstActivationObserved"] = pending
        self.flush()

    def configure_json(self, path, update):
        path = Path(path)
        value = json.loads(path.read_text())
        update(value)
        path.write_text(json.dumps(value, indent=2) + "\n")
        path.chmod(0o600)

    def standalone(self):
        key = "forward-standalone"
        record, _ = self.installations[key]
        port = available_port()
        self.configure_json(record["configRefs"]["forward"], lambda value: value.update(managementPort=port))
        token = Path(Path(record["dataDir"]) / "forward/management.token").read_text().strip()
        self.secret_values.add(token)
        self.cli(key, "start")
        self.running(key)
        config = forward_api(port, token, "/api/v1/config")
        draft = forward_api(port, token, "/api/v1/config/draft", "PUT",
                            {"expectedRevision": config["draftRevision"], "project": config["project"]})
        revision = draft["draftRevision"]
        validated = forward_api(port, token, "/api/v1/config/validate", "POST", {"revision": revision})
        assert validated["valid"] and validated["revision"] == revision
        current = forward_api(port, token, "/api/v1/system")
        operation = forward_api(port, token, "/api/v1/config/apply", "POST",
                                {"revision": revision, "expectedActiveRevision": current["activeRevision"]}, expected=202)
        deadline = time.monotonic() + 40
        while time.monotonic() < deadline:
            result = forward_api(port, token, "/api/v1/operations/" + operation["operationId"])
            if result["state"] != "running":
                assert result["state"] == "succeeded", "Empty standalone project apply failed"
                break
            time.sleep(0.1)
        else:
            raise RuntimeError("Standalone apply timed out")
        assert forward_api(port, token, "/api/v1/system")["activeRevision"] == revision
        self.stopped(key)
        self.cli(key, "start")
        self.running(key)
        assert forward_api(port, token, "/api/v1/system")["activeRevision"] == revision
        self.standalone_forwarding(key, port, token, revision)
        self.stopped(key)
        self.report["roles"][key].update(runtimeLifecyclePassed=True, emptyDraftSaveValidateApply=True,
                                         appliedRevisionRestoredAfterRestart=True, databaseRequired=False)
        self.flush()

    def standalone_forwarding(self, key, port, token, active_revision):
        # Reuse the existing real loopback IEC104 peer, not mocked application state.
        directory = ROOT / "tests/forward"
        if str(directory) not in sys.path:
            sys.path.insert(0, str(directory))
        from forward_policy_api_test import Source
        source = None
        receiver = None
        try:
            source = Source()
            receiver = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
            receiver.bind(("127.0.0.1", 0))
            receiver.settimeout(0.2)
            preview = forward_api(port, token, "/api/v1/config/iec104-preview", "POST", {
                "remoteAddress": "127.0.0.1", "remotePort": source.port, "remoteCommonAddress": 1,
                "listenAddress": "127.0.0.1", "listenPort": available_port(), "localCommonAddress": 1,
                "pointsCsv": "id,name,type,inputIoa,outputIoa\np,Standalone measurement,13,1,1001\n"})
            project = preview["project"]
            project["channels"][0]["config"]["automaticGeneralInterrogation"] = False
            output = next(channel for channel in project["channels"] if channel["id"] == "output")
            output.update(name="Owned loopback UDP target", protocol=3, role=2, config={
                "type": "udp-sender", "remoteAddress": "127.0.0.1", "remotePort": receiver.getsockname()[1],
                "localAddress": "127.0.0.1", "localPort": 0, "payloadProfileId": "powercomm.point.v1",
                "maximumDatagramBytes": 1400, "batchWindowMs": 1, "maximumPointsPerBatch": 1,
                "ackMode": 0, "ackTimeoutMs": 1000, "maximumRetries": 2, "maximumPendingBatches": 256})
            for binding in project["bindings"]:
                if binding["channelId"] == "output":
                    binding["address"] = {"type": "udp", "key": "standalone.measurement"}
            project["forwardRules"][0]["sendPolicy"] = {"mode": "everyUpdate", "durable": False}
            current = forward_api(port, token, "/api/v1/config")
            draft = forward_api(port, token, "/api/v1/config/draft", "PUT",
                                {"expectedRevision": current["draftRevision"], "project": project})
            revision = draft["draftRevision"]
            assert forward_api(port, token, "/api/v1/config/validate", "POST", {"revision": revision})["valid"]
            operation = forward_api(port, token, "/api/v1/config/apply", "POST",
                                    {"revision": revision, "expectedActiveRevision": active_revision}, expected=202)
            deadline = time.monotonic() + 40
            while time.monotonic() < deadline:
                result = forward_api(port, token, "/api/v1/operations/" + operation["operationId"])
                if result["state"] != "running":
                    assert result["state"] == "succeeded", "Standalone IEC104/UDP configuration apply failed"
                    break
                time.sleep(0.1)
            else:
                raise RuntimeError("Standalone IEC104/UDP apply timed out")
            observed = []
            for index, value in enumerate((42.5, 84.25)):
                if index:
                    self.stopped(key)
                    self.cli(key, "start")
                    self.running(key)
                    assert forward_api(port, token, "/api/v1/system")["activeRevision"] == revision
                source.send([(value, 0)])
                deadline = time.monotonic() + 15
                while time.monotonic() < deadline:
                    try:
                        datagram, _ = receiver.recvfrom(65507)
                    except socket.timeout:
                        continue
                    sample = native_udp_sample(datagram)
                    if sample["value"] == value:
                        assert sample["key"] == "standalone.measurement"
                        assert sample["validity"] == 0 and sample["flags"] == 0
                        assert sample["timestampKind"] == 0, "No source time may be invented for untimed IEC104 input"
                        observed.append(sample)
                        break
                else:
                    raise RuntimeError("Standalone real IEC104 input did not reach UDP target")
            assert not source.failures, "Owned IEC104 source failed"
            self.report["roles"][key]["standaloneForwarding"] = {
                "input": "real loopback IEC104 type 13 simulator", "output": "native UDP powercomm.point.v1",
                "valuesBeforeAndAfterRestart": [row["value"] for row in observed],
                "pointMappingVerified": True, "goodQualityPreserved": True,
                "missingSourceTimePreserved": True, "appliedRevisionRestored": True,
                "scadaProcessRequired": False, "businessDatabaseRequired": False}
            self.flush()
        finally:
            if source is not None:
                source.close()
            if receiver is not None:
                receiver.close()

    @contextmanager
    def mysql(self):
        mysqld, mysql = shutil.which("mysqld"), shutil.which("mysql")
        if not mysqld or not mysql:
            raise RuntimeError("Real MySQL 8 binaries are required")
        version, _ = self.command("mysql-version", [mysqld, "--version"], timeout=10)
        if "Ver 8." not in version or "MariaDB" in version:
            raise RuntimeError("Requires real MySQL 8; compatible servers do not substitute")
        root = self.work / "mysql"
        root.mkdir(mode=0o700)
        data = root / "data"
        data.mkdir(mode=0o700)
        self.command("mysql-initialize", [mysqld, "--no-defaults", "--initialize-insecure", f"--datadir={data}"], timeout=90)
        port = available_port()
        client = [mysql, "--no-defaults", f"--socket={root}/mysql.sock", "-uroot", "--batch", "--skip-column-names"]
        self.report["disposableMysqlStopped"] = False
        self.flush()
        process = subprocess.Popen([mysqld, "--no-defaults", f"--datadir={data}", "--bind-address=127.0.0.1",
                                    f"--port={port}", "--mysqlx=0", f"--socket={root}/mysql.sock",
                                    f"--pid-file={root}/mysql.pid", f"--log-error={root}/mysql.log"],
                                   env=self.clean_env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        try:
            deadline = time.monotonic() + 45
            while time.monotonic() < deadline:
                if process.poll() is not None:
                    raise RuntimeError("Disposable MySQL exited during startup")
                result = subprocess.run(client, input="SELECT 1;\n", text=True, env=self.clean_env,
                                        stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=5)
                if result.returncode == 0:
                    break
                time.sleep(0.2)
            else:
                raise RuntimeError("Disposable MySQL startup timed out")
            password = self.secret()
            self.command("mysql-new-database-and-user", client, input_text=(
                "CREATE DATABASE powercommscada CHARACTER SET utf8mb4 COLLATE utf8mb4_0900_as_cs;\n"
                "CREATE USER 'powercommscada_app'@'127.0.0.1' IDENTIFIED BY '" + password + "';\n"
                "GRANT ALL ON powercommscada.* TO 'powercommscada_app'@'127.0.0.1';\n"), timeout=15)
            count, _ = self.command("mysql-confirm-empty-schema", client,
                                    input_text="SELECT COUNT(*) FROM information_schema.tables WHERE table_schema='powercommscada';\n")
            assert count.strip() == "0", "Migration only runs against the verified empty disposable database"
            yield port, password, client
        finally:
            # Use SQL shutdown first: host AppArmor may prohibit signalling mysqld.
            subprocess.run(client, input="SHUTDOWN;\n", text=True, env=self.clean_env,
                           stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=10)
            try:
                process.wait(timeout=20)
            except subprocess.TimeoutExpired:
                try:
                    process.terminate()
                    process.wait(timeout=10)
                except (OSError, subprocess.TimeoutExpired):
                    pass
            self.report["disposableMysqlStopped"] = process.poll() is not None
            self.flush()

    def certificates(self):
        directory = self.work / "tls"
        directory.mkdir(mode=0o700)
        for name in ("server", "client"):
            self.command("tls-" + name, ["openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-days", "1",
                                        "-keyout", directory / (name + ".key"), "-out", directory / (name + ".crt"),
                                        "-subj", "/CN=" + ("localhost" if name == "server" else "acceptance-client"),
                                        "-addext", "subjectAltName=DNS:localhost,IP:127.0.0.1"], timeout=30)
            (directory / (name + ".key")).chmod(0o600)
            (directory / (name + ".crt")).chmod(0o600)
        encoded = subprocess.check_output(["openssl", "x509", "-in", str(directory / "client.crt"), "-outform", "DER"], timeout=10)
        return directory, hashlib.sha256(encoded).hexdigest()

    def managed(self):
        tls, fingerprint = self.certificates()
        with self.mysql() as (mysql_port, password, mysql_client):
            pepper, bootstrap = self.secret(32), self.secret(24)
            combined, combined_release = self.installations["auxiliary-combined"]
            center, _ = self.installations["central-center"]
            node, _ = self.installations["central-node"]
            environment = delivery_package.runtime_environment(combined_release)
            environment["POWERCOMMSCADA_MYSQL_PASSWORD"] = password
            self.command("packaged-mysql-migration", [combined_release / "bin/powercommscada-migrate-mysql",
                                                      "--port", mysql_port, "--backup-confirmed"], env=environment, timeout=120)
            tables, migration_files = migration_inventory()
            schema, _ = self.command("packaged-schema45-inventory", mysql_client, input_text=(
                "SELECT COALESCE(MAX(logical_version),0) FROM powercommscada.powercommscada_schema_migrations;\n"
                "SELECT table_name FROM information_schema.tables WHERE table_schema='powercommscada' "
                "AND table_type='BASE TABLE' ORDER BY table_name;\n"))
            assert schema.strip().splitlines() == [str(SCHEMA_VERSION), *tables], "Packaged migrator did not install the exact registered schema45 table inventory"
            critical = {
                ("iam_subject_role_scope_bindings", "scope_match_policy"): ("varchar(32)", "NO", "exact_v1"),
                ("recovery_observation_streams", "record_schema_version"): ("smallint unsigned", "NO", "1"),
                ("recovery_observation_streams", "last_fence_sequence"): ("bigint unsigned", "NO", "0"),
                ("recovery_observation_streams", "last_fence_monotonic_nanos"): ("bigint unsigned", "NO", "0"),
                ("recovery_observation_streams", "source_positions_bytes"): ("longblob", "YES", "<NULL>"),
                ("project_publication_batch_nodes", "applied_proof"): ("mediumblob", "YES", "<NULL>"),
                ("project_publication_batch_nodes", "ready_proof"): ("mediumblob", "YES", "<NULL>"),
                ("observation_mono_heads", "next_sequence"): ("bigint unsigned", "NO", "<NULL>"),
                ("history_retention_tasks", "task_state"): ("varchar(16)", "NO", "<NULL>"),
                ("history_retention_tasks", "next_eligible_at"): ("datetime(6)", "NO", "<NULL>"),
                ("history_retention_policies", "row_version"): ("bigint unsigned", "NO", "<NULL>"),
                ("history_retention_commands", "record_bytes"): ("longblob", "NO", "<NULL>"),
            }
            selection = " OR ".join("(table_name='" + table + "' AND column_name='" + column + "')" for table, column in critical)
            columns, _ = self.command("packaged-schema45-critical-columns", mysql_client, input_text=(
                "SELECT table_name,column_name,column_type,is_nullable,COALESCE(column_default,'<NULL>') "
                "FROM information_schema.columns WHERE table_schema='powercommscada' AND (" + selection + ") ORDER BY table_name,column_name;\n"))
            expected = ["\t".join((*key, *critical[key])) for key in sorted(critical)]
            assert columns.strip().splitlines() == expected, "Packaged schema45 critical types/defaults/nullability differ from the versioned DDL"
            self.report["packagedSchema"] = {"version": SCHEMA_VERSION, "tables": tables,
                "tableCount": len(tables), "migrationInputsSha256": migration_files,
                "criticalColumns": [{"table": table, "column": column, "type": value[0], "nullable": value[1] == "YES", "default": value[2]}
                                    for (table, column), value in critical.items()]}
            # The capture tool validates every migration checksum and all closed
            # table inventory entries in one repeatable-read snapshot.
            capture_password, capture_key = self.secret(), self.secret(32)
            self.command("mysql-capture-readonly-account", mysql_client, input_text=(
                "CREATE USER 'capture_reader'@'127.0.0.1' IDENTIFIED BY '" + capture_password + "';\n"
                "GRANT SELECT ON powercommscada.* TO 'capture_reader'@'127.0.0.1';\n"))
            capture_env = delivery_package.runtime_environment(combined_release)
            capture_env.update(POWERCOMMSCADA_CAPTURE_KEY=capture_key, POWERCOMMSCADA_CAPTURE_DB_PASSWORD=capture_password)
            artifact = self.work / "schema45.pcspkg"
            capture = combined_release / "bin/powercommscada-package-capture"
            exported, _ = self.command("packaged-empty-instance-capture", [capture, "export", "--port", mysql_port,
                "--database", "powercommscada", "--username", "capture_reader", "--output", artifact,
                "--source-deployment", "installed-acceptance", "--source-identity-domain", "isolated-acceptance", "--key-reference", "test:ephemeral-key"], env=capture_env, capture_stdout=True)
            verified, _ = self.command("packaged-empty-instance-verify", [capture, "verify", "--input", artifact], env=capture_env, capture_stdout=True)
            captured = json.loads(exported)
            assert captured == json.loads(verified), "Packaged capture did not authenticate its own exact metadata"
            assert int(captured["sourceSchemaVersion"]) == SCHEMA_VERSION and len(captured["participants"]) == PARTICIPANT_COUNT
            self.report["packagedSchema"].update(participants=PARTICIPANT_COUNT, migrationChecksumsVerifiedByCapture=True,
                                                 selectOnlyCaptureAuthenticated=True)
            self.flush()
            for record in (combined, center):
                http, ingress = available_port(), available_port()
                def update_scada(value):
                    value["http"] = {"listenAddress": "127.0.0.1", "port": http}
                    identity = value["identity"]
                    identity.update(bootstrapDefaultAdministrator=True,
                                    bootstrapInitialPasswordSecretRef="env:POWERCOMMSCADA_BOOTSTRAP_PASSWORD",
                                    allowedOrigins=[f"http://127.0.0.1:{http}"])
                    identity["mysql"]["port"] = mysql_port
                    value["forwardIngress"] = {"enabled": True, "listenAddress": "127.0.0.1", "port": ingress,
                        "caCertificatePath": str(tls / "client.crt"), "serverCertificatePath": str(tls / "server.crt"),
                        "serverPrivateKeyPath": str(tls / "server.key"), "registrations": [{
                            "nodeId": "acceptance-node", "machineIdentityId": "acceptance-machine",
                            "certificateSha256": fingerprint, "projectIds": ["default-project"]}]}
                self.configure_json(record["configRefs"]["scada"], update_scada)
                secret_file = Path(record["configRefs"]["scadaSecrets"])
                secret_file.write_text(f"POWERCOMMSCADA_MYSQL_PASSWORD='{password}'\n"
                                       f"POWERCOMMSCADA_IDENTITY_PEPPER_V1='{pepper}'\n"
                                       f"POWERCOMMSCADA_BOOTSTRAP_PASSWORD='{bootstrap}'\n")
                secret_file.chmod(0o600)
                target = combined if record is combined else node
                def update_forward(value):
                    value.update(nodeId="acceptance-node", authorityId="acceptance-scada",
                                 machineId="acceptance-machine", allowFirstActivation=True,
                                 scada={"host": "127.0.0.1", "port": ingress, "peerName": "localhost",
                                        "caFile": str(tls / "server.crt"), "certificateFile": str(tls / "client.crt"),
                                        "privateKeyFile": str(tls / "client.key")})
                self.configure_json(target["configRefs"]["forward"], update_forward)
            try:
                # Reserve an unlistening port so the negative DB test cannot
                # accidentally reach any unrelated database service.
                with socket.socket() as unavailable:
                    unavailable.bind(("127.0.0.1", 0))
                    unavailable_port = unavailable.getsockname()[1]
                    self.configure_json(center["configRefs"]["scada"], lambda value:
                                        value["identity"]["mysql"].update(port=unavailable_port))
                    try:
                        self.expect_start_rejected("central-center", "unavailableDatabaseRejected")
                    finally:
                        self.configure_json(center["configRefs"]["scada"], lambda value:
                                            value["identity"]["mysql"].update(port=mysql_port))
                # No applied snapshot exists and the center is stopped. The
                # initial managed node must not report ready while disconnected.
                self.expect_start_rejected("central-node", "offlineFirstActivationRejected")
                self.lifecycle("auxiliary-combined", pending=True)
                self.cli("central-center", "start")
                self.cli("central-node", "start")
                self.running("central-center")
                self.running("central-node", pending=True)
                # Before any applied snapshot exists, the managed daemon may
                # intentionally exit on center disconnect. Verify restart here;
                # independent continuation is exercised after browser publication.
                self.stopped("central-node")
                self.stopped("central-center")
                self.cli("central-center", "start")
                self.running("central-center")
                self.cli("central-node", "start")
                self.running("central-node", pending=True)
                self.stopped("central-node")
                self.stopped("central-center")
                for key in ("central-center", "central-node"):
                    self.report["roles"][key].update(runtimeLifecyclePassed=True,
                                                     pendingFirstActivationObserved=key.endswith("node"))
                self.report["managedStartupScope"] = "Authenticated process readiness and pending first activation; publication/data validated separately by browser loops"
                self.flush()
            finally:
                for key in ("central-node", "central-center", "auxiliary-combined"):
                    self.cli(key, "stop", check=False)

    def browser(self):
        if self.args.skip_browser:
            for name in REQUIRED_CASES:
                if name != "four-role-installation":
                    self.report["cases"][name].update(status="skipped", reason="--skip-browser explicitly requests a partial run")
            self.report["notValidated"].append("All installed business/lease/monitoring cases (--skip-browser)")
            self.flush()
            return
        browser_required = bool(set(self.selected_cases) & ({row[0] for row in LOOP_CASES} | {"fire-monitoring", "specialized-monitoring"}))
        if browser_required and not Path(self.args.browser).is_file():
            raise RuntimeError("Configured browser executable is missing")
        fixture = Path(self.args.build_dir) / "tests/integration/powercommscada_minimal_loop_fixture"
        if any(row[0] in self.selected_cases for row in LOOP_CASES) and not fixture.is_file():
            raise RuntimeError("Build the minimal-loop fixture target before acceptance")
        if "scope-lease" in self.selected_cases:
            env, programs = self.installed_environment()
            with self.case("scope-lease", programs=programs) as directory:
                self.command("installed-scope-lease", [sys.executable, ROOT / "tests/tools/run_scope_lease_mysql.py",
                    "--build-dir", self.args.build_dir, "--output", directory / "artifacts"], env=env, timeout=300)
                evidence = self.read_case_evidence(directory / "artifacts/lease-process.json")
                assert evidence["status"] == "passed" and evidence["leaseLoss"]["exitCode"] == 4
                assert evidence["leaseLoss"]["listenerClosed"] and evidence["replacement"]["oldProofLifetimeDrained"]
                assert evidence["replacement"]["normalStopExitCode"] == 0
                assert evidence["cleanupCompleted"] is True
                self.report["cases"]["scope-lease"]["evidence"] = str((directory / "artifacts/lease-process.json").relative_to(self.output))
        for case in LOOP_CASES:
            name, runner, _, artifact_env, evidence_name = case
            if name not in self.selected_cases:
                continue
            keys = ("central-center", "central-node") if name == "central-baseline" else ("auxiliary-combined", "auxiliary-combined")
            env, programs = self.installed_environment(*keys)
            programs["fixture"] = {"path": str(fixture.resolve()), "sha256": sha256_file(fixture), "role": "test-fixture-only"}
            with self.case(name, programs=programs) as directory:
                artifacts = directory / "artifacts"
                artifacts.mkdir(mode=0o700)
                env["POWERCOMMSCADA_SCREEN_ARTIFACT_DIR"] = str(artifacts / "screens")
                if artifact_env:
                    env[artifact_env] = str(artifacts)
                env["POWERCOMM_TEST_CLEANUP_EVIDENCE"] = str(artifacts / "cleanup.json")
                if runner == "control":
                    env["POWERCOMMSCADA_CONTROL_ARTIFACT"] = str(artifacts / evidence_name)
                if name == "auxiliary-scope":
                    env["POWERCOMMSCADA_LOOP_DIAGNOSTICS"] = "1"
                self.command(name + "-installed-loop", case_command(case, self.args), env=env, timeout=540)
                cleanup = self.read_case_evidence(artifacts / "cleanup.json")
                assert cleanup.get("cleanupCompleted") is True and cleanup.get("mysqlStopped") is True and cleanup.get("ephemeralDataAndSecretsDeleted") is True
                self.report["cases"][name]["cleanupCompleted"] = True
                if evidence_name:
                    evidence = self.read_case_evidence(artifacts / evidence_name)
                    self.validate_loop_evidence(name, evidence)
                    self.report["cases"][name]["evidence"] = str((artifacts / evidence_name).relative_to(self.output))
                for key in set(keys):
                    delivery_package.verify_package(self.installations[key][1], check_runtime=False)
                    self.report["roles"][key]["installedBrowserLoopPassed"] = True
        if "fire-monitoring" in self.selected_cases:
            self.monitoring("fire-monitoring", 117)
        if "specialized-monitoring" in self.selected_cases:
            self.monitoring("specialized-monitoring", 38)

    def read_case_evidence(self, path):
        if not path.is_file() or path.is_symlink():
            raise RuntimeError("Required real scenario evidence is missing: " + str(path))
        value = json.loads(path.read_text())
        if value.get("failure") or value.get("error") or value.get("failedStage"):
            raise RuntimeError("Scenario evidence retains a failure: " + str(path))
        return value

    @staticmethod
    def validate_loop_evidence(name, evidence):
        if name == "auxiliary-scope":
            assert evidence["oldSubscription"]["closed"] and evidence["oldSubscription"]["messagesAfterClosure"] == 0
            assert evidence["secondInstallation"] and evidence["movedHistoryDenied"]
        elif name.startswith("control-"):
            expected = {"control-manual": ("protocol-scenes", 10), "control-automatic": ("protocol-automatic", 4),
                        "control-release": ("protocol-release", 2)}[name]
            assert evidence["mode"] == expected[0] and len(evidence["wire"]) == expected[1]
            assert evidence["restartNoReplay"] and sorted(evidence["permissives"]) == ["fault", "maintenance", "remote"]
            if name == "control-release":
                assert evidence["release"]["operation"]["status"] == "completed" and evidence["commands"][0]["status"] == "result_unknown"
            elif name == "control-automatic":
                assert evidence["systemRevoked"]
            else:
                assert evidence["refreshPaused"]
        else:
            assert evidence.get("complete") is True, "The business scenario did not reach its final evidence checkpoint"
            if name == "template-lifecycle":
                assert evidence["batchUnknown"]["refreshDidNotResubmit"] and evidence["batchUnknown"]["thirdDeviceUnchanged"]
            elif name == "center-calculation":
                assert evidence["batchReady"]["runtimeReady"] and len(evidence["batchReady"]["nodes"]) == 2
                assert evidence["reconnectedBatch"]["runtimeReady"] and evidence["rawDuringCenterStop"]
            elif name == "observation-mono":
                assert evidence["persistedReceipt"]["sqlCommitted"] and evidence["receiptUnchangedAfterNewLiveInputs"]
            elif name.startswith("history-"):
                assert evidence["expectedNonemptySource"] == ("events" if name.endswith("events") else "realtime")
                assert evidence["persisted"]["samples"] and evidence["cancelCommandVerified"]

    def monitoring(self, profile, point_count):
        env, programs = self.installed_environment()
        simulator = Path(self.args.build_dir) / "tests/integration/powercommscada_auxiliary_demo_simulator"
        if not simulator.is_file():
            raise RuntimeError("Build the read-only monitoring simulator before acceptance")
        programs["simulator"] = {"path": str(simulator.resolve()), "sha256": sha256_file(simulator), "role": "loopback-test-simulator-only"}
        state = self.work / profile
        self.demo_states.append((profile, state))
        base = [sys.executable, ROOT / "tests/tools/run_auxiliary_demo.py"]
        options = ["--scenario-profile", profile, "--build-dir", self.args.build_dir, "--state-dir", state, "--http-port", "0"]
        with self.case(profile, programs=programs) as directory:
            try:
                self.command(profile + "-start", base + ["start"] + options, env=env, timeout=360)
                if profile == "specialized-monitoring":
                    self.command(profile + "-engineering-browser", ["node", ROOT / "tests/tools/run_specialized_monitoring_browser.cjs", state,
                        "--engineering", "--no-revocation"], env=env, timeout=540)
                else:
                    self.command(profile + "-browser", ["node", ROOT / "tests/tools/fire-monitoring/browser.cjs", state], env=env, timeout=240)
                self.command(profile + "-verify", ["node", ROOT / "tests/tools" / profile / "verify.mjs", state], env=env, timeout=300)
                current = self.read_case_evidence(state / "acceptance.json")
                assert current["currentPoints"] == point_count and current["reconnectedPoints"] == point_count
                assert current["unexpectedControlFrames"] == 0 and current["controlEnabled"] is False
                restart = ROOT / "tests/tools" / profile / "verify-restart.mjs"
                self.command(profile + "-restart-before", ["node", restart, state, "before"], env=env, timeout=240)
                self.command(profile + "-stop-before-restart", base + ["stop"] + options, env=env, timeout=120)
                self.command(profile + "-explicit-restart", base + ["start"] + options, env=env, timeout=360)
                self.command(profile + "-restart-after", ["node", restart, state, "after"], env=env, timeout=240)
                restarted = self.read_case_evidence(state / "restart-after.json")
                assert restarted["currentPoints"] == point_count and restarted["originalEvidenceVerified"] and restarted["controlFrames"] == 0
                if profile == "specialized-monitoring":
                    self.command(profile + "-revocation", ["node", ROOT / "tests/tools/run_specialized_monitoring_browser.cjs", state,
                        "--revocation-only"], env=env, timeout=240)
                    revoked = self.read_case_evidence(state / "browser-evidence/revocation-evidence.json")
                else:
                    revoked = self.read_case_evidence(state / "browser-evidence/evidence.json")
                assert revoked["completedAt"] and revoked["revokedRead"]["status"] in (401, 403)
                self.report["cases"][profile].update(points=point_count, zeroControlFrames=True, fixedHistoryWindowPreserved=True,
                                                    revokedOpenViewAndNewRead=True)
            finally:
                _, code = self.command(profile + "-stop-final", base + ["stop"] + options, env=env, timeout=120, check=False)
                self.report["cases"][profile]["processCleanupPassed"] = code == 0
                self.retain_monitoring_evidence(state, directory)
                if code:
                    raise RuntimeError("Read-only monitoring supervisor did not stop")

    def retain_monitoring_evidence(self, state, directory):
        secrets_path = state / "secrets.json"
        if secrets_path.is_file():
            for value in json.loads(secrets_path.read_text()).values():
                if isinstance(value, str):
                    self.secret_values.add(value)
        destination = directory / "artifacts"
        destination.mkdir(mode=0o700, exist_ok=True)
        # Explicit allowlist: no configuration, certificate, password, queue or
        # database file is ever moved into retained evidence.
        paths = [state / name for name in ("verified.json", "acceptance.json", "restart-before.json", "restart-after.json",
            "provisioned.json", "provision-progress.json", "browser-publication.json", "initial-history-seed.json", "failure.json", "cleanup.json")]
        paths += list((state / "browser-evidence").glob("*"))
        paths += list(state.glob("*.log"))
        for path in paths:
            if not path.is_file() or path.is_symlink():
                continue
            target = destination / path.relative_to(state)
            target.parent.mkdir(parents=True, mode=0o700, exist_ok=True)
            shutil.copyfile(path, target)
            target.chmod(0o600)
            if path.suffix in (".json", ".log"):
                self.scrub(target)
        self.report["cases"][self.active_case]["artifacts"] = [
            {"path": str(path.relative_to(self.output)), "sha256": sha256_file(path)}
            for path in sorted(destination.rglob("*")) if path.is_file()]

    def run(self):
        package_path = Path(self.args.package)
        if not package_path.is_file():
            raise ValueError("Deployment acceptance requires the complete package archive")
        digest = hashlib.sha256()
        with package_path.open("rb") as archive:
            for chunk in iter(lambda: archive.read(1024 * 1024), b""):
                digest.update(chunk)
        self.report["packageSha256"] = digest.hexdigest()
        source = self.work / "source"
        source.mkdir(mode=0o755)
        delivery_package.extract_package(package_path, source)
        manifest = delivery_package.verify_package(source)
        assert set(manifest["components"]) == {"Forward", "Scada"}
        self.validate_schema(source / "manifest.json", "source-package-schema")
        self.report["packageId"] = manifest["packageId"]
        self.report["sourceManifestSha256"] = hashlib.sha256((source / "manifest.json").read_bytes()).hexdigest()
        self.report["sources"] = manifest["sources"]
        self.report["productVersion"] = manifest["productVersion"]
        self.report["compatibility"] = manifest.get("compatibility")
        self.report["releaseEligible"] = manifest.get("releaseEligible", False)
        assert self.report["releaseEligible"] is False, "This acceptance freezes a development package only"
        tool_inputs = [ROOT / "tests/tools" / name for name in ("run_unified_deployment.py", "run_minimal_loop.py",
            "run_control_loop.py", "run_scope_lease_mysql.py", "run_auxiliary_demo.py", "installed_runtime.py")]
        tool_inputs += list((ROOT / "tests/e2e").glob("*.cjs"))
        tool_inputs += list((ROOT / "tests/tools/fire-monitoring").glob("*"))
        tool_inputs += list((ROOT / "tests/tools/specialized-monitoring").glob("*"))
        tool_inputs.append(ROOT / "tests/tools/run_specialized_monitoring_browser.cjs")
        tool_inputs.append(ROOT / "tests/e2e/package-lock.json")
        tool_inputs += [ROOT / "tests/integration" / name for name in ("minimal_loop_fixture.cpp", "auxiliary_demo_simulator.cpp", "test_mysql_identity_maintenance.cpp")]
        self.report["acceptanceInputsSha256"] = {str(path.relative_to(ROOT)): sha256_file(path)
                                                for path in sorted(tool_inputs) if path.is_file()}
        fixture_binaries = [Path(self.args.build_dir) / "tests/integration" / name for name in
            ("powercommscada_minimal_loop_fixture", "powercommscada_auxiliary_demo_simulator", "powercommscada_integration_mysql_identity_maintenance")]
        required_binaries = []
        if any(row[0] in self.selected_cases for row in LOOP_CASES):
            required_binaries.append(fixture_binaries[0])
        if {"fire-monitoring", "specialized-monitoring"} & set(self.selected_cases):
            required_binaries.append(fixture_binaries[1])
        if "scope-lease" in self.selected_cases:
            required_binaries.append(fixture_binaries[2])
        if not all(path.is_file() for path in required_binaries):
            raise RuntimeError("Build the selected cases' required fixture/simulator targets before installed acceptance")
        self.report["acceptanceBinariesSha256"] = {str(path.resolve()): sha256_file(path) for path in fixture_binaries if path.is_file()}
        self.flush()
        with self.case("four-role-installation"):
            for scenario, role in (("forward", "standalone"), ("auxiliary", "combined"),
                                   ("central", "center"), ("central", "node")):
                self.install(scenario, role)
            self.standalone()
            self.managed()
            assert len(self.report["roles"]) == 4 and all(role["runtimeLifecyclePassed"] for role in self.report["roles"].values())
        self.browser()
        complete = required_cases_passed(self.report)
        selected_passed = selected_cases_passed(self.report)
        self.report.update(checksPassed=selected_passed, selectedScenariosPassed=selected_passed,
                           passed=False, complete=False, requiredScenariosPassed=complete,
                           finishedAtUtc=datetime.now(timezone.utc).isoformat())
        self.flush()

    def preserve_diagnostics(self):
        """Retain only known diagnostic logs; never copy credentials or configs."""
        candidates = []
        for key, (record, _) in self.installations.items():
            directory = Path(record["dataDir"]) / ".runtime"
            candidates.extend((key + "-" + name, directory / name)
                              for name in ("forward.log", "scada.log"))
        candidates.extend(("mysql-" + name, self.work / "mysql" / name)
                          for name in ("mysql.log", "initialize.log"))
        retained = []
        limit = 8 * 1024 * 1024
        for label, source in candidates:
            if not source.is_file() or source.is_symlink():
                continue
            size = source.stat().st_size
            with source.open("rb") as stream:
                if size > limit:
                    stream.seek(-limit, os.SEEK_END)
                content = stream.read(limit).decode("utf-8", errors="replace")
            for value in sorted(self.secret_values, key=len, reverse=True):
                content = content.replace(value, "<ephemeral-secret>")
            destination = self.output / ("diagnostic-" + label)
            descriptor = os.open(destination, os.O_WRONLY | os.O_CREAT | os.O_TRUNC | os.O_NOFOLLOW, 0o600)
            with os.fdopen(descriptor, "w") as output:
                output.write(content)
            destination.chmod(0o600)
            retained.append({"log": destination.name, "tailTruncated": size > limit})
        self.report["diagnostics"] = retained

    def close(self):
        stopped = True
        for key in reversed(self.installations):
            try:
                status = self.cli(key, "stop", check=False)
                stopped &= status is not None and all(not row["processRunning"] for row in status["components"].values())
            except (OSError, ValueError, RuntimeError, subprocess.SubprocessError):
                stopped = False
        demo_cleanup = []
        for profile, state in self.demo_states:
            try:
                # stop is idempotent and verifies process start-time identity;
                # never signal an arbitrary PID from a stale file.
                _, code = self.command(profile + "-cleanup-stop", [sys.executable, ROOT / "tests/tools/run_auxiliary_demo.py", "stop",
                    "--scenario-profile", profile, "--state-dir", state], check=False, timeout=120)
                if code:
                    stopped = False
                    demo_cleanup.append({"profile": profile, "processesStopped": False, "dataDeleted": False})
                    continue
                cleanup_path = state / "cleanup.json"
                if (state / "mysql-location.json").exists():
                    cleanup = self.read_case_evidence(cleanup_path)
                    if not (cleanup.get("cleanupCompleted") is True and cleanup.get("ownedChildProcessesStopped") is True
                            and cleanup.get("mysqlStopped") is True and cleanup.get("remainingProcessIds") == []):
                        raise RuntimeError("Monitoring child cleanup is uncertain; preserve its datadir")
                location = state / "mysql-location.json"
                if location.is_file():
                    database = Path(json.loads(location.read_text())["directory"])
                    owner = database / "owner.json"
                    if database.parent != Path("/tmp") or database.is_symlink() or not database.name.startswith("powercommscada-aux-mysql-"):
                        raise RuntimeError("Refusing to delete an unknown monitoring MySQL directory")
                    if owner.is_file() and json.loads(owner.read_text()).get("stateDir") == str(state):
                        shutil.rmtree(database)
                    elif database.exists():
                        raise RuntimeError("Monitoring MySQL ownership marker mismatch")
                demo_cleanup.append({"profile": profile, "processesStopped": True, "dataDeleted": True})
            except (OSError, ValueError, KeyError, RuntimeError, subprocess.SubprocessError):
                stopped = False
                demo_cleanup.append({"profile": profile, "processesStopped": False, "dataDeleted": False})
        self.report["monitoringCleanup"] = demo_cleanup
        self.report["cleanupCompleted"] = stopped
        # Copy component and MySQL diagnostics while the private working tree
        # still exists, including failures whose CLI output is intentionally terse.
        try:
            self.preserve_diagnostics()
        except OSError:
            self.report["diagnosticRetentionFailed"] = True
            stopped = False  # Keep the original logs available for investigation.
        if stopped and self.report.get("disposableMysqlStopped", True):
            shutil.rmtree(self.work)
            self.report["ephemeralDataAndSecretsDeleted"] = True
        else:
            self.report["preservedWorkDirectory"] = str(self.work)
            self.report["ephemeralDataAndSecretsDeleted"] = False
        self.report["cleanupCompleted"] = stopped and self.report.get("disposableMysqlStopped", True)
        drift = fingerprint_drift(self.report)
        self.report["acceptanceInputsUnchanged"] = not drift
        if drift:
            self.report["inputDrift"] = drift
            self.report["failureCode"] = "ACCEPTANCE_INPUTS_CHANGED"
            self.report.setdefault("failure", "Acceptance source, fixture binary or package input changed during this run")
        complete = (required_cases_passed(self.report)
                    and self.report["cleanupCompleted"] and not self.report.get("failure"))
        self.report.update(passed=complete, complete=complete, selectedScenariosPassed=selected_cases_passed(self.report))
        self.flush()
        for path in self.output.rglob("*"):
            if path.is_file() and path.suffix in (".json", ".log"):
                self.scrub(path)


def available_port():
    with socket.socket() as reservation:
        reservation.bind(("127.0.0.1", 0))
        return reservation.getsockname()[1]


def native_udp_sample(payload):
    """Decode the existing Framework powercomm.point.v1 wire format for evidence."""
    if len(payload) < 22:
        raise RuntimeError("Native UDP sample is truncated")
    magic, schema, kind, timestamp_kind, validity, flags, key_size, raw_size, timestamp = struct.unpack(
        ">4sBBBBHHHq", payload[:22])
    if magic != b"PCPV" or schema != 1 or kind != 3 or len(payload) != 22 + key_size + raw_size + 8:
        raise RuntimeError("Unexpected native UDP sample wire format")
    return {"key": payload[22:22 + key_size].decode("utf-8"), "value": struct.unpack(">d", payload[-8:])[0],
            "validity": validity, "flags": flags, "timestampKind": timestamp_kind, "sourceTimestamp": timestamp}


def forward_api(port, token, path, method="GET", body=None, expected=200):
    connection = http.client.HTTPConnection("127.0.0.1", port, timeout=5)
    headers = {"Authorization": "Bearer " + token, "Accept": "application/json"}
    data = None
    if body is not None:
        data = json.dumps(body)
        headers["Content-Type"] = "application/json"
    try:
        connection.request(method, path, data, headers)
        response = connection.getresponse()
        payload = response.read(4 * 1024 * 1024)
        if response.status != expected:
            raise RuntimeError(f"Standalone API {method} {path} returned {response.status}")
        return json.loads(payload)["data"]
    finally:
        connection.close()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--package", type=Path, required=True)
    parser.add_argument("--build-dir", type=Path, default=ROOT / ".build/linux")
    parser.add_argument("--browser", default="/usr/bin/google-chrome")
    parser.add_argument("--output-dir", type=Path, help="A new directory for protected logs/result.json")
    parser.add_argument("--skip-browser", action="store_true", help="Explicit partial run; complete and passed remain false")
    parser.add_argument("--cases", type=parse_cases, metavar="CASE[,CASE...]",
                        help="Explicit partial selection; four-role-installation always runs. Names: " + ",".join(REQUIRED_CASES))
    args = parser.parse_args()
    if args.cases is not None and args.skip_browser:
        parser.error("--cases and --skip-browser are separate explicit partial-run choices")
    args.package, args.build_dir = args.package.resolve(), args.build_dir.resolve()
    acceptance = Acceptance(args)
    result = 1
    try:
        acceptance.run()
        result = 0
    except (OSError, ValueError, KeyError, AssertionError, RuntimeError, subprocess.SubprocessError) as error:
        acceptance.report["failure"] = str(error)
        acceptance.report["failedAtUtc"] = datetime.now(timezone.utc).isoformat()
        acceptance.flush()
        print("Unified deployment acceptance failed; inspect protected evidence", file=sys.stderr)
    finally:
        acceptance.close()
    if result == 0:
        result = result_exit_code(acceptance.report, partial=acceptance.report["partialRun"])
    print(f"Evidence: {acceptance.output / 'result.json'}")
    return result


if __name__ == "__main__":
    raise SystemExit(main())
