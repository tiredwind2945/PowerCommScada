#!/usr/bin/env python3
"""Exercise a unified development package using fresh user-mode deployments.

Owns every temporary process, MySQL 8 database, loopback port and credential.
Never selects a host database or field device. Systemd and Windows are not tested.
"""
from __future__ import annotations

import argparse
from contextlib import contextmanager
from datetime import datetime, timezone
import hashlib
import http.client
import importlib.util
import json
import os
from pathlib import Path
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


class Acceptance:
    def __init__(self, args):
        self.args = args
        if args.output_dir:
            self.output = Path(args.output_dir).resolve()
            self.output.mkdir(parents=True, mode=0o700, exist_ok=False)
        else:
            self.output = Path(tempfile.mkdtemp(prefix="powercomm-deployment-evidence-"))
        self.output.chmod(0o700)
        self.work = Path(tempfile.mkdtemp(prefix="pcdeploy-"))
        self.secret_values = set()
        self.installations = {}
        self.sequence = 0
        self.clean_env = {key: value for key, value in os.environ.items()
                          if not key.startswith("POWERCOMM") and key not in {"MYSQL_PWD", "NOTIFY_SOCKET"}}
        self.report = {"schemaVersion": 1, "purpose": "unified-development-deployment-acceptance",
                       "startedAtUtc": datetime.now(timezone.utc).isoformat(),
                       "package": str(Path(args.package).resolve()), "checks": [], "roles": {},
                       "browserSkipped": bool(args.skip_browser), "passed": False, "complete": False,
                       "notValidated": ["Windows deployment", "real systemd service control", "field devices", "capacity/HA"]}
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

    def command(self, label, command, *, env=None, input_text=None, timeout=120, check=True):
        self.sequence += 1
        log = self.output / f"{self.sequence:02d}-{label}.log"
        entry = {"check": label, "command": [str(part) for part in command], "log": log.name}
        print(f"Running {label}; log: {log}", flush=True)
        with log.open("w") as output:
            log.chmod(0o600)
            process = subprocess.Popen([str(part) for part in command], cwd=ROOT,
                                       env=env or self.clean_env, stdin=subprocess.PIPE if input_text is not None else subprocess.DEVNULL,
                                       stdout=output, stderr=subprocess.STDOUT, text=True, start_new_session=True)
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
        self.report["checks"].append(entry)
        self.flush()
        if check and entry["exitCode"]:
            raise RuntimeError(label + " failed; inspect protected log " + log.name)
        return log.read_text(errors="replace"), entry["exitCode"]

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
        output, _ = self.command(key + "-install", command, timeout=240)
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
                                    timeout=100, check=check)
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
            scope_tables = ("project_point_assignment_sets", "project_point_assignments",
                            "project_scope_security_heads", "project_scope_graphs",
                            "project_scope_security_points", "project_scope_plans", "project_scope_operations")
            table_names = ",".join("'" + name + "'" for name in scope_tables)
            schema, _ = self.command("packaged-schema37-equipment-scope", mysql_client, input_text=(
                "SELECT COALESCE(MAX(logical_version),0) FROM powercommscada.powercommscada_schema_migrations;\n"
                "SELECT COUNT(*) FROM information_schema.tables WHERE table_schema='powercommscada' "
                "AND table_name IN (" + table_names + ");\n"
                "SELECT CONCAT(column_default,':',is_nullable) FROM information_schema.columns "
                "WHERE table_schema='powercommscada' AND table_name='iam_subject_role_scope_bindings' "
                "AND column_name='scope_match_policy';\n"))
            assert schema.strip().splitlines() == ["37", "7", "exact_v1:NO"], "Packaged migrator did not install schema37 and exact-policy equipment scope resources"
            self.report["packagedSchema"] = {"version": 37, "scopeTables": list(scope_tables),
                                            "scopeMatchPolicyDefault": "exact_v1", "policyNullable": False}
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
            self.report["notValidated"].append("Installed-launcher publication/IEC104/UDP/history/restart browser loops (--skip-browser)")
            self.flush()
            return
        if not Path(self.args.browser).is_file():
            raise RuntimeError("Configured browser executable is missing")
        fixture = Path(self.args.build_dir) / "tests/integration/powercommscada_minimal_loop_fixture"
        if not fixture.is_file():
            raise RuntimeError("Build the minimal-loop fixture target before acceptance")
        for name, scada_key, forward_key in (("auxiliary", "auxiliary-combined", "auxiliary-combined"),
                                              ("central", "central-center", "central-node")):
            scada_release = self.installations[scada_key][1]
            forward_release = self.installations[forward_key][1]
            env = dict(self.clean_env)
            # Host mysqld follows its own loader/AppArmor policy. The fixture
            # has its build RUNPATH; only its QMYSQL plugin is selected here.
            # Actual product children get bundled libraries from their launchers.
            env.pop("LD_LIBRARY_PATH", None)
            env["QT_PLUGIN_PATH"] = str(scada_release / "plugins")
            env["PATH"] = self.clean_env.get("PATH", "/usr/local/bin:/usr/bin:/usr/sbin:/bin:/sbin")
            env["POWERCOMM_TEST_SCADA_EXECUTABLE"] = str(scada_release / "bin/powercomm-scada-launch")
            env["POWERCOMM_TEST_FORWARD_EXECUTABLE"] = str(forward_release / "bin/powercomm-launch")
            command = [sys.executable, ROOT / "tests/tools/run_minimal_loop.py",
                       "--build-dir", self.args.build_dir, "--browser", self.args.browser, "--only-browser",
                       "--forwarding", "--alarms", "--reconcile"]
            if name == "auxiliary":
                command.extend(["--equipment-scope", "--screens"])
                env["POWERCOMMSCADA_LOOP_DIAGNOSTICS"] = "1"
                artifacts = self.output / "auxiliary-scope-artifacts"
                artifacts.mkdir(mode=0o700)
                env["POWERCOMMSCADA_EQUIPMENT_SCOPE_ARTIFACT_DIR"] = str(artifacts)
            self.command(name + "-installed-browser-loop", command, env=env,
                         timeout=480 if name == "auxiliary" else 360)
            if name == "auxiliary":
                assert (artifacts / "evidence.json").is_file(), "Installed scope browser did not retain its real scenario evidence"
                self.report["installedEquipmentScope"] = {"passed": True,
                    "evidence": "auxiliary-scope-artifacts/evidence.json",
                    "scadaLauncher": str(scada_release / "bin/powercomm-scada-launch"),
                    "forwardLauncher": str(forward_release / "bin/powercomm-launch")}
            for key in {scada_key, forward_key}:
                delivery_package.verify_package(self.installations[key][1], check_runtime=False)
                self.report["roles"][key]["installedBrowserLoopPassed"] = True
            self.flush()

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
        self.flush()
        for scenario, role in (("forward", "standalone"), ("auxiliary", "combined"),
                               ("central", "center"), ("central", "node")):
            self.install(scenario, role)
        self.standalone()
        self.managed()
        self.browser()
        self.report.update(checksPassed=True, passed=not self.args.skip_browser, complete=not self.args.skip_browser,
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
        else:
            self.report["preservedWorkDirectory"] = str(self.work)
        self.flush()
        for path in self.output.glob("*.log"):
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
    args = parser.parse_args()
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
    print(f"Evidence: {acceptance.output / 'result.json'}")
    return result


if __name__ == "__main__":
    raise SystemExit(main())
