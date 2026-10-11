#!/usr/bin/env python3
"""Storage migration and confirmed retention against an owned real Forwarder.

Each test owns its process, data directory and ephemeral loopback listener.
Database fixtures are confined to those temporary directories; no deployment,
systemd service, or external database is contacted.
"""
from __future__ import annotations

import argparse
from collections import Counter
import copy
from datetime import datetime, timezone
import hashlib
import json
from pathlib import Path
import re
import socket
import sqlite3
import subprocess
import sys
import unittest
from urllib.parse import urlsplit

import management_api_test as management

ROOT = Path(__file__).resolve().parents[2]
EXECUTABLE = ROOT / ".build/linux-forward/server/forward/powercomm-forwarderd"
WEB_ROOT = ROOT / "web/forward/dist/client"
STORAGE = "/api/v1/storage"
VALIDATE_OPENAPI = False
CONTRACT_COUNTS = Counter()


def utc_now():
    return datetime.now(timezone.utc).isoformat(timespec="milliseconds").replace("+00:00", "Z")


class StorageApiTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        management.EXECUTABLE = EXECUTABLE
        management.WEB_ROOT = WEB_ROOT
        management.ManagementApiTests.setUpClass.__func__(cls)
        if VALIDATE_OPENAPI:
            from jsonschema import Draft202012Validator, FormatChecker
            cls.contract = json.loads((ROOT / "contracts/forward/management/v1/openapi.json").read_text())
            cls.validator_type = Draft202012Validator
            cls.format_checker = FormatChecker()
            cls.validators = {}

    setUp = management.ManagementApiTests.setUp
    wait_for = management.ManagementApiTests.wait_for
    save = management.ManagementApiTests.save
    validate = management.ManagementApiTests.validate
    apply = management.ManagementApiTests.apply
    wait_operation = management.ManagementApiTests.wait_operation

    def api(self, path, method="GET", body=None, status=200, **kwargs):
        actual, headers, raw = self.service.request(path, method, body, **kwargs)
        self.assertEqual(actual, status, f"{method} {path}: {raw.decode(errors='replace')}\n{self.service.log()}")
        self.assertIn("application/json", headers["Content-Type"])
        payload = json.loads(raw)
        if VALIDATE_OPENAPI and urlsplit(path).path.startswith(STORAGE):
            bare = urlsplit(path).path.removeprefix("/api/v1")
            operation = self.contract["paths"][bare][method.lower()]
            response = operation["responses"].get(str(status), operation["responses"]["default"])
            while "$ref" in response:
                resolved = self.contract
                for part in response["$ref"][2:].split("/"):
                    resolved = resolved[part]
                response = resolved
            key = (method, bare, status)
            if key not in self.validators:
                schema = {"components": self.contract["components"], **response["content"]["application/json"]["schema"]}
                self.validator_type.check_schema(schema)
                self.validators[key] = self.validator_type(schema, format_checker=self.format_checker)
            errors = list(self.validators[key].iter_errors(payload))
            self.assertFalse(errors, f"OpenAPI {key}: " + "; ".join(
                f"{list(error.absolute_path)}: {error.message}" for error in errors[:5]))
            CONTRACT_COUNTS[key] += 1
        if status >= 400:
            for field in ("code", "message", "traceId"):
                self.assertTrue(payload["error"][field])
            self.assertIsInstance(payload["error"]["resource"], str)
            return payload["error"]
        return payload["data"]

    def database(self):
        connection = sqlite3.connect(self.service.data / "forwarder.db", timeout=3)
        connection.execute("PRAGMA foreign_keys=ON")
        return connection

    def policy_body(self, policy=None, draft=None, revision=None):
        current = self.api(STORAGE)
        return {"expectedDraftRevision": draft or self.api("/api/v1/config/status")["draftRevision"],
                "expectedPolicyRevision": revision or current["policyRevision"],
                "policy": policy or current["policy"]}

    def maintenance_body(self, draft=None, revision=None):
        current = self.api(STORAGE)
        return {"expectedDraftRevision": draft or self.api("/api/v1/config/status")["draftRevision"],
                "expectedPolicyRevision": revision or current["policyRevision"], "confirm": True}

    def small_policy(self):
        policy = self.api(STORAGE)["policy"]
        policy.update(revisionCount=2, operationsCount=1, auditCount=2, importHistoryCount=1, logsCount=1)
        return policy

    def assert_start_refused(self, message):
        result = subprocess.run(
            [str(EXECUTABLE), "--management-port", "0", "--data-dir", str(self.service.data),
             "--web-root", str(self.web_root)], cwd=ROOT, stdin=subprocess.DEVNULL,
            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=10)
        output = result.stdout.decode(errors="replace").replace(self.service.token, "<test-token>")
        self.assertNotEqual(result.returncode, 0, output)
        self.assertIn(message, output)
        self.assertNotIn("Management listening", output)

    def seed_retention(self):
        """Install historic, valid empty projects and real pending queue records while stopped."""
        self.service.stop()
        now = utc_now()
        with self.database() as db:
            project, sha = db.execute("SELECT project,sha256 FROM revisions ORDER BY id LIMIT 1").fetchone()
            db.executemany("INSERT INTO revisions(id,project,sha256,status,created_at) VALUES(?,?,?,'draft',?)",
                           [(index, project, sha, now) for index in range(2, 11)])
            db.executemany("INSERT OR REPLACE INTO metadata(key,value) VALUES(?,?)",
                           [("draft", "10"), ("active", "4"), ("previous", "3"), ("validated", "5")])
            # Unknown nonterminal states are retained conservatively, including across restart.
            db.executemany("INSERT INTO operations(id,revision,state,error,created_at) VALUES(?,?,?,'',?)", [
                ("live-1", "1", "queued", "2020-01-01T00:00:00.000Z"),
                ("live-2", "2", "pending", "2020-01-01T00:00:00.000Z"),
                ("old-1", "7", "succeeded", "2020-01-01T00:00:00.000Z"),
                ("old-2", "8", "failed", "2020-01-01T00:00:00.000Z"),
                ("new-1", "8", "succeeded", now), ("new-2", "8", "cancelled", now)])
            for job, revision, created in (("old-import", 7, "2020-01-01T00:00:00.000Z"), ("kept-import", 6, now)):
                provenance = {"jobId": job, "baseRevision": "1", "operator": "single-admin-token",
                              "source": {"fileName": "retained.csv", "format": "csv", "sha256": "a" * 64, "bytes": 42},
                              "mapping": {"id": 0, "name": 1, "type": 2, "inputIoa": 3, "outputIoa": 4},
                              "inputChannelId": "input", "outputChannelId": "output", "rowCount": 1,
                              "preflight": {"state": "passed"}}
                db.execute("INSERT INTO import_history(job_id,revision,provenance,created_at) VALUES(?,?,?,?)",
                           (job, revision, json.dumps(provenance).encode(), created))
            db.executemany("INSERT INTO audit(time,action,resource,result,trace_id) VALUES(?,'fixture','storage','ok',?)",
                           [("2020-01-01T00:00:00.000Z", "old"), (now, "a"), (now, "b"), (now, "c")])
            db.executemany("INSERT INTO runtime_logs(time,level,resource,message) VALUES(?,'info','fixture',?)",
                           [("2020-01-01T00:00:00.000Z", "old"), (now, "a"), (now, "b"), (now, "c")])
        authority = json.loads((self.service.data / "authority.json").read_text())["changes"][-1]["state"]
        self.event_file = authority["eventDatabase"]
        self.outbox_file = f"forwarding-authority-{authority['generation']}.db"
        with sqlite3.connect(self.service.data / self.event_file) as db:
            payload = json.dumps({"eventId": "pending-event", "value": True})
            db.execute("INSERT INTO streams(stream_id,project_id,node_id,next_sequence,ack_next_sequence) VALUES('pending-stream','old-project','old-node',2,1)")
            db.execute("INSERT INTO events(stream_id,sequence,event_id,config_revision,payload,payload_bytes,stored_at) VALUES('pending-stream',1,'pending-event','1',?,?,?)",
                       (payload, len(payload.encode()), now))
        with sqlite3.connect(self.service.data / self.outbox_file) as db:
            payload = json.dumps({"pending": True}, separators=(",", ":"))
            db.execute("INSERT INTO requests(scope,channel,payload,sha256,bytes,stored_at) VALUES(?,?,?,?,?,?)",
                       ("f" * 64, "old-output", payload, hashlib.sha256(payload.encode()).hexdigest(), len(payload), now))
        self.service.start()
        self.wait_for(lambda: self.api("/api/v1/config/status"), lambda value: value["state"] == "idle")

    def queue_rows(self):
        with sqlite3.connect(self.service.data / self.event_file) as db:
            event = db.execute("SELECT * FROM events").fetchall()
            stream = db.execute("SELECT * FROM streams").fetchall()
        with sqlite3.connect(self.service.data / self.outbox_file) as db:
            outbox = db.execute("SELECT * FROM requests").fetchall()
        return event, stream, outbox

    def test_authenticated_preview_is_read_only_and_reports_actual_limits(self):
        self.api(STORAGE, authenticated=False, status=401)
        self.api(STORAGE, headers={"Authorization": "Bearer invalid-token"}, status=401)
        config = self.api("/api/v1/config/status")
        before = self.api(STORAGE)
        self.assertEqual(before["schemaVersion"], 3)
        self.assertEqual(before["policyRevision"], "1")
        self.assertIsNone(before["lastMaintenance"])
        self.assertEqual(before["preview"]["protectedRevisions"]["draft"], config["draftRevision"])
        usage = before["usage"]
        self.assertTrue(usage["queuesExcludedFromMaintenance"])
        self.assertEqual(usage["minimumFreeBytes"], "67108864")
        self.assertEqual(usage["database"]["maximumPages"], "65536")
        self.assertEqual(int(usage["database"]["maximumDatabaseBytes"]),
                         65536 * int(usage["database"]["pageSizeBytes"]))
        for file in [usage["database"], *usage["queues"]]:
            self.assertEqual(Path(file["file"]).name, file["file"])
            for field in ("databaseBytes", "walBytes", "shmBytes"):
                self.assertRegex(file[field], r"^[0-9]+$")
        self.assertEqual(before["counts"], self.api(STORAGE)["counts"])
        self.assertEqual(self.api("/api/v1/config/status"), config)
        self.assertEqual(self.api(STORAGE + "?unknown=1", status=400)["code"], "INVALID_QUERY")

    def test_policy_dual_cas_preserves_active_and_unsaved_configuration(self):
        original = self.api("/api/v1/config")
        self.validate(original["draftRevision"])
        self.apply(original["draftRevision"])
        project = copy.deepcopy(original["project"])
        project["storageTestExtension"] = {"preserve": True}
        self.save(project)
        before = self.api("/api/v1/config")
        body = self.policy_body(self.small_policy())
        changed = self.api(STORAGE + "/policy", "PUT", body)
        self.assertEqual(changed["policyRevision"], "2")
        self.assertEqual(changed["policy"], body["policy"])
        self.assertEqual(self.api("/api/v1/config"), before)
        self.assertIsNone(changed["lastMaintenance"])
        self.assertEqual(self.api(STORAGE + "/policy", "PUT", body, status=409)["code"], "POLICY_REVISION_CONFLICT")
        body.update(expectedPolicyRevision="2", expectedDraftRevision=original["draftRevision"])
        self.assertEqual(self.api(STORAGE + "/policy", "PUT", body, status=409)["code"], "REVISION_CONFLICT")
        with self.database() as db:
            self.assertEqual(db.execute("SELECT COUNT(*) FROM audit WHERE action='storage.policy'").fetchone()[0], 1)
            self.assertEqual(db.execute("SELECT COUNT(*) FROM audit WHERE action='storage.maintenance'").fetchone()[0], 0)

    def test_strict_policy_confirmation_and_version_guards(self):
        body = self.policy_body()
        for changes in ({"extra": True}, {"expectedPolicyRevision": 1}, {"expectedDraftRevision": "-1"}):
            with self.subTest(body=changes):
                self.assertEqual(self.api(STORAGE + "/policy", "PUT", {**body, **changes}, status=400)["code"], "INVALID_REQUEST")
        for field, value in (("revisionCount", 1), ("revisionCount", 1001), ("revisionCount", 2.5),
                             ("revisionCount", True), ("logsCount", 2001), ("auditDays", 0), ("auditCount", 1000001)):
            with self.subTest(field=field, value=value):
                invalid = {**body, "policy": {**body["policy"], field: value}}
                self.assertEqual(self.api(STORAGE + "/policy", "PUT", invalid, status=400)["code"], "INVALID_REQUEST")
        for policy in ({key: value for key, value in body["policy"].items() if key != "logsDays"},
                       {**body["policy"], "extra": 1}):
            self.api(STORAGE + "/policy", "PUT", {**body, "policy": policy}, status=400)
        maintenance = self.maintenance_body()
        for changes in ({"confirm": False}, {"confirm": "true"}, {"extra": 1}, {"expectedPolicyRevision": 1}):
            self.api(STORAGE + "/maintenance", "POST", {**maintenance, **changes}, status=400)
        self.api(STORAGE + "/maintenance", "POST", {key: value for key, value in maintenance.items() if key != "confirm"}, status=400)
        self.assertEqual(self.api(STORAGE + "/maintenance", "POST", {**maintenance, "expectedDraftRevision": "0"}, status=409)["code"], "REVISION_CONFLICT")
        self.assertEqual(self.api(STORAGE + "/maintenance", "POST", {**maintenance, "expectedPolicyRevision": "0"}, status=409)["code"], "POLICY_REVISION_CONFLICT")
        self.assertEqual(self.api(STORAGE)["policyRevision"], "1")
        self.assertIsNone(self.api(STORAGE)["lastMaintenance"])

    def test_real_v1_migration_preserves_applied_project_and_existing_bytes(self):
        original = self.api("/api/v1/config")
        self.validate(original["draftRevision"])
        self.apply(original["draftRevision"])
        before = self.api("/api/v1/config")
        self.service.stop()
        with self.database() as db:
            saved = db.execute("SELECT id,project,sha256 FROM revisions ORDER BY id").fetchall()
            db.execute("DROP TABLE storage_policy")
            db.execute("DROP TABLE import_history")
            db.execute("PRAGMA user_version=1")
        self.service.start()
        after = self.api("/api/v1/config")
        for key in ("draftRevision", "activeRevision", "previousRevision", "validatedRevision", "project"):
            self.assertEqual(after[key], before[key])
        self.assertEqual(self.api(STORAGE)["policyRevision"], "1")
        with self.database() as db:
            self.assertEqual(db.execute("PRAGMA user_version").fetchone()[0], 3)
            self.assertEqual(db.execute("SELECT id,project,sha256 FROM revisions ORDER BY id").fetchall(), saved)
        updated_at = self.api(STORAGE)["policyUpdatedAt"]
        self.service.stop()
        self.service.start()
        self.assertEqual(self.api(STORAGE)["policyUpdatedAt"], updated_at)

    def test_future_version_and_failed_migration_refuse_start_without_overwriting(self):
        self.service.stop()
        with self.database() as db:
            saved = db.execute("SELECT * FROM revisions").fetchall()
            metadata = db.execute("SELECT * FROM metadata ORDER BY key").fetchall()
            db.execute("PRAGMA user_version=4")
        self.assert_start_refused("数据库版本不受当前服务支持")
        with self.database() as db:
            self.assertEqual(db.execute("PRAGMA user_version").fetchone()[0], 4)
            self.assertEqual(db.execute("SELECT * FROM revisions").fetchall(), saved)
            self.assertEqual(db.execute("SELECT * FROM metadata ORDER BY key").fetchall(), metadata)
            db.execute("DROP TABLE storage_policy")
            db.execute("DROP TABLE import_history")
            db.execute("PRAGMA user_version=1")
            db.execute("CREATE TABLE storage_policy(legacy TEXT)")
            db.execute("INSERT INTO storage_policy VALUES('do-not-overwrite')")
        self.assert_start_refused("数据库逐版迁移失败，旧数据和版本未覆盖")
        with self.database() as db:
            self.assertEqual(db.execute("PRAGMA user_version").fetchone()[0], 1)
            self.assertEqual(db.execute("SELECT legacy FROM storage_policy").fetchone()[0], "do-not-overwrite")
            self.assertEqual(db.execute("SELECT COUNT(*) FROM sqlite_master WHERE name='import_history'").fetchone()[0], 0)
            self.assertEqual(db.execute("SELECT * FROM revisions").fetchall(), saved)
            self.assertEqual(db.execute("SELECT * FROM metadata ORDER BY key").fetchall(), metadata)

    def test_confirmed_maintenance_retains_live_revisions_and_never_deletes_pending_queues(self):
        self.seed_retention()
        queues = self.queue_rows()
        before_config = self.api("/api/v1/config")
        self.api(STORAGE + "/policy", "PUT", self.policy_body(self.small_policy()))
        before = self.api(STORAGE)
        self.assertEqual(before["counts"]["revisions"], 10)
        self.assertEqual(before["preview"]["delete"]["revisions"], 2)
        self.assertEqual(before["preview"]["protectedRevisionCount"], 7)
        self.assertEqual(before["preview"]["nonterminalOperations"], 2)
        self.assertEqual(before["preview"]["protectedRevisions"], {"draft": "10", "active": "4", "previous": "3", "validated": "5",
                                                                  "nonterminalOperations": 2, "retainedImportHistory": 1, "queueSourceRevisionCount": 0})
        files = {item["file"] for item in before["usage"]["queues"]}
        self.assertIn(self.event_file, files)
        self.assertIn(self.outbox_file, files)
        maintained = self.api(STORAGE + "/maintenance", "POST", self.maintenance_body())
        last = maintained["lastMaintenance"]
        self.assertEqual(last["removed"], before["preview"]["delete"])
        self.assertEqual(last["draftRevision"], "10")
        self.assertEqual(last["policyRevision"], "2")
        self.assertEqual(last["checkpoint"]["mode"], "PASSIVE")
        self.assertEqual(last["checkpoint"]["stage"], "beforeMaintenance")
        self.assertGreaterEqual(last["checkpoint"]["busy"], 0)
        self.assertEqual(self.api("/api/v1/config"), before_config)
        self.assertEqual(self.queue_rows(), queues)
        with self.database() as db:
            self.assertEqual([row[0] for row in db.execute("SELECT id FROM revisions ORDER BY id")], [1, 2, 3, 4, 5, 6, 9, 10])
            self.assertEqual(db.execute("SELECT COUNT(*) FROM operations WHERE state NOT IN ('succeeded','failed','cancelled')").fetchone()[0], 2)
            self.assertEqual(db.execute("SELECT revision FROM import_history").fetchall(), [(6,)])
            self.assertEqual(db.execute("SELECT COUNT(*) FROM audit WHERE action='storage.maintenance'").fetchone()[0], 1)
        history = self.api("/api/v1/config/import-history")
        self.assertEqual(history["total"], 1)
        self.assertEqual(history["items"][0]["jobId"], "kept-import")
        self.service.stop()
        self.service.start()
        self.assertEqual(self.api(STORAGE)["lastMaintenance"], last)
        self.assertEqual(self.queue_rows(), queues)

    def test_failed_storage_audits_roll_back_and_allow_same_cas_retry(self):
        self.seed_retention()
        policy = self.policy_body(self.small_policy())
        trigger = "CREATE TRIGGER storage_failure BEFORE INSERT ON audit WHEN NEW.action LIKE 'storage.%' BEGIN SELECT RAISE(ABORT,'injected-storage-audit'); END"
        with self.database() as db:
            db.execute(trigger)
        self.assertEqual(self.api(STORAGE + "/policy", "PUT", policy, status=503)["code"], "STORAGE_UNAVAILABLE")
        self.assertEqual(self.api(STORAGE)["policyRevision"], "1")
        self.assertEqual(self.api("/api/v1/config/status")["state"], "idle")
        with self.database() as db:
            db.execute("DROP TRIGGER storage_failure")
        self.api(STORAGE + "/policy", "PUT", policy)
        maintenance = self.maintenance_body()
        before = self.api(STORAGE)
        with self.database() as db:
            db.execute(trigger)
        self.assertEqual(self.api(STORAGE + "/maintenance", "POST", maintenance, status=503)["code"], "STORAGE_UNAVAILABLE")
        after = self.api(STORAGE)
        self.assertEqual(after["counts"], before["counts"])
        self.assertEqual(after["preview"]["delete"], before["preview"]["delete"])
        self.assertIsNone(after["lastMaintenance"])
        self.assertEqual(self.api("/api/v1/config/status")["state"], "idle")
        with self.database() as db:
            db.execute("DROP TRIGGER storage_failure")
        self.assertEqual(self.api(STORAGE + "/maintenance", "POST", maintenance)["lastMaintenance"]["removed"], before["preview"]["delete"])

    def test_configuration_startup_in_progress_rejects_policy_and_maintenance(self):
        with socket.socket() as source:
            source.bind(("127.0.0.1", 0))
            source.listen(1)
            source.settimeout(5)
            project = self.api("/api/v1/config")["project"]
            project["channels"] = [{"id": "held-client", "name": "Awaiting real IEC104 general interrogation",
                                    "enabled": True, "protocol": 0, "role": 0,
                                    "config": {"type": "iec104-client", "remoteAddress": "127.0.0.1",
                                               "port": source.getsockname()[1], "commonAddress": 1,
                                               "automaticGeneralInterrogation": True,
                                               "autoReconnect": False, "reconnectIntervalMs": 1000}}]
            revision = self.save(project)["draftRevision"]
            self.validate(revision)
            policy = self.policy_body()
            maintenance = self.maintenance_body()
            operation = self.api("/api/v1/config/apply", "POST", {"revision": revision, "expectedActiveRevision": None}, status=202)
            connection, _ = source.accept()
            with connection:
                # Keep the real TCP endpoint open without completing startup GI.
                self.assertEqual(self.api("/api/v1/config/status")["state"], "applying")
                self.assertEqual(self.api(STORAGE + "/policy", "PUT", policy, status=409)["code"], "OPERATION_IN_PROGRESS")
                self.assertEqual(self.api(STORAGE + "/maintenance", "POST", maintenance, status=409)["code"], "OPERATION_IN_PROGRESS")
                self.assertIsNone(self.api(STORAGE)["lastMaintenance"])
            self.wait_operation(operation["operationId"], succeeded=False)

    def test_policy_revision_above_javascript_safe_integer_is_exact(self):
        self.service.stop()
        with self.database() as db:
            db.execute("UPDATE storage_policy SET revision=9007199254740993")
        self.service.start()
        current = self.api(STORAGE)
        self.assertEqual(current["policyRevision"], "9007199254740993")
        body = self.policy_body()
        result = self.api(STORAGE + "/policy", "PUT", body)
        self.assertEqual(result["policyRevision"], "9007199254740994")
        self.assertEqual(self.api(STORAGE + "/policy", "PUT", body, status=409)["code"], "POLICY_REVISION_CONFLICT")


def main():
    global EXECUTABLE, WEB_ROOT, VALIDATE_OPENAPI
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--executable", type=Path, default=EXECUTABLE)
    parser.add_argument("--web-root", type=Path, default=WEB_ROOT)
    parser.add_argument("--validate-openapi", action="store_true")
    options, remaining = parser.parse_known_args()
    EXECUTABLE = options.executable.resolve()
    WEB_ROOT = options.web_root.resolve()
    VALIDATE_OPENAPI = options.validate_openapi
    program = unittest.main(argv=[sys.argv[0], *remaining], verbosity=2, exit=False)
    if VALIDATE_OPENAPI:
        print("Validated storage OpenAPI responses:", sum(CONTRACT_COUNTS.values()))
        print(json.dumps([{"method": key[0], "path": key[1], "status": key[2], "count": count}
                          for key, count in sorted(CONTRACT_COUNTS.items())]))
    sys.exit(0 if program.result.wasSuccessful() else 1)


if __name__ == "__main__":
    main()
