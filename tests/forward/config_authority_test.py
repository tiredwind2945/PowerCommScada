#!/usr/bin/env python3
"""Real-process authority transitions; only isolated loopback IEC104 fixtures are used."""
import argparse
import base64
import hashlib
import json
import os
from pathlib import Path
import socket
import subprocess
import sys
import time
import unittest

import management_api_test as management


def canonical(value):
    return json.dumps(value, separators=(",", ":"), sort_keys=True, ensure_ascii=False).encode()


def saved_snapshot(path, project, node="node-1"):
    model = canonical(project)
    saved = {"formatVersion": 1, "projectId": "project-1", "nodeId": node,
             "publicationId": "publication-1", "configRevision": "revision-1",
             "modelSchemaVersion": 6, "modelBytes": len(model),
             "modelSha256": hashlib.sha256(model).hexdigest(),
             "projectModelBase64": base64.b64encode(model).decode()}
    saved["snapshotSha256"] = hashlib.sha256(canonical(saved)).hexdigest()
    path.write_bytes(canonical(saved))


class ConfigAuthorityTests(unittest.TestCase):
    setUpClass = classmethod(management.ManagementApiTests.setUpClass.__func__)
    setUp = management.ManagementApiTests.setUp
    api = management.ManagementApiTests.api
    wait_for = management.ManagementApiTests.wait_for
    save = management.ManagementApiTests.save
    validate = management.ManagementApiTests.validate
    apply = management.ManagementApiTests.apply
    wait_operation = management.ManagementApiTests.wait_operation
    activate_server = management.ManagementApiTests.activate_server

    def run_cli(self, arguments, code=0):
        completed = subprocess.run([str(management.EXECUTABLE), *map(str, arguments)],
                                   stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=15)
        self.assertEqual(completed.returncode, code, completed.stdout.decode(errors="replace"))
        return completed.stdout

    def authority(self):
        return json.loads((self.service.data / "authority.json").read_text())

    def managed_identity(self, node="node-1", owner="scada-test", snapshot=None):
        return ["--managed-node-id", node, "--managed-authority-id", owner,
                "--managed-snapshot", snapshot or self.service.data / "applied.json"]

    def transition(self, action, generation, code=0, identity=True):
        arguments = ["--authority-action", action, "--data-dir", self.service.data,
                     "--authority-expected-generation", generation, "--authority-actor", "regression-test",
                     "--authority-reason", "Explicit isolated authority transition"]
        if identity:
            arguments += self.managed_identity()
        return self.run_cli(arguments, code)

    def local_denied(self, text=None):
        output = self.run_cli(["--management-port", 0, "--data-dir", self.service.data,
                               "--web-root", self.web_root], 2)
        if text:
            self.assertIn(text.encode(), output)

    def assert_not_listening(self, port):
        with socket.socket() as connection:
            connection.settimeout(0.2)
            self.assertNotEqual(connection.connect_ex(("127.0.0.1", port)), 0)

    def test_enrollment_blocks_old_local_runtime_and_release_requires_fresh_apply(self):
        project, revision = self.activate_server()
        port = project["channels"][0]["config"]["port"]
        before = (self.service.data / "authority.json").read_bytes()
        self.transition("enroll", 1, code=2)  # A live process owns the same directory lock.
        self.assertEqual((self.service.data / "authority.json").read_bytes(), before)
        self.assertEqual(self.service.stop(), 0)
        self.transition("enroll", 99, code=2)
        collision = self.service.data / "events-authority-2.db"
        collision.write_bytes(b"preserve existing evidence")
        self.transition("enroll", 1, code=2)
        self.assertEqual(collision.read_bytes(), b"preserve existing evidence")
        collision.unlink()
        self.transition("enroll", 1)
        self.local_denied("authority mismatch")
        self.assert_not_listening(port)
        for identity in (self.managed_identity(node="wrong-node"), self.managed_identity(owner="wrong-owner")):
            self.run_cli(identity, 2)
        # A valid applied fixture exercises the actual managed process restart path.
        saved_snapshot(self.service.data / "applied.json", project)
        with (self.directory / "managed.log").open("wb") as log:
            managed = subprocess.Popen([str(management.EXECUTABLE), *map(str, self.managed_identity())],
                                       stdout=log, stderr=subprocess.STDOUT)
            self.addCleanup(lambda: managed.poll() is None and (managed.kill(), managed.wait(timeout=5)))
            deadline = time.monotonic() + 8
            while time.monotonic() < deadline:
                self.assertIsNone(managed.poll(), (self.directory / "managed.log").read_text())
                if "Managed runtime restored" in (self.directory / "managed.log").read_text():
                    break
                time.sleep(0.04)
            else:
                self.fail("Managed process failed to restore the applied fixture")
            with socket.create_connection(("127.0.0.1", port), timeout=2):
                pass
            self.transition("release", 2, code=2)
            managed.kill()  # Lock recovery is also checked after an abrupt process exit.
            managed.wait(timeout=5)
        self.local_denied("authority mismatch")
        self.transition("release", 1, code=2)
        wrong = ["--authority-action", "release", "--data-dir", self.service.data,
                 "--authority-expected-generation", "2", "--authority-actor", "test", "--authority-reason", "wrong owner",
                 *self.managed_identity(owner="wrong-owner")]
        self.run_cli(wrong, 2)
        self.transition("release", 2)
        self.service.start()
        config = self.api("/api/v1/config")
        self.assertIsNone(config["activeRevision"])
        self.assertIsNone(config["validatedRevision"])
        self.assert_not_listening(port)
        self.assertEqual(config["draftRevision"], revision)
        self.api("/api/v1/config/apply", "POST", {"revision": revision, "expectedActiveRevision": None}, status=409)
        self.validate(revision)
        self.apply(revision)
        history = self.authority()["changes"]
        self.assertEqual([item["action"] for item in history], ["initialize", "enroll", "release"])
        self.assertEqual([item["state"]["generation"] for item in history], [1, 2, 3])
        self.assertTrue(all(item["actor"] and item["reason"] and item["osUser"] for item in history))
        self.assertTrue((self.service.data / "events.db").exists())
        self.assertTrue((self.service.data / "events-authority-2.db").exists())
        self.assertTrue((self.service.data / "events-authority-3.db").exists())
        self.service.stop()
        self.transition("enroll", 3, code=2)  # An old managed snapshot cannot be adopted as a new enrollment.
        self.service.start()
        self.assertEqual(self.api("/api/v1/config")["activeRevision"], revision)

    def test_legacy_local_requires_explicit_migration(self):
        project, revision = self.activate_server()
        self.service.stop()
        (self.service.data / "authority.json").unlink()  # Simulates pre-upgrade deployment data.
        self.local_denied("explicit migrate-local")
        self.assert_not_listening(project["channels"][0]["config"]["port"])
        self.transition("migrate-local", 1, code=2, identity=False)
        self.transition("migrate-local", 0, identity=False)
        self.service.start()
        self.assertEqual(self.api("/api/v1/config")["activeRevision"], revision)
        self.assertEqual(self.authority()["changes"][0]["action"], "migrate-local")

    def test_managed_migration_checks_snapshot_and_node_before_writing(self):
        project = self.api("/api/v1/config")["project"]
        self.service.stop()
        (self.service.data / "authority.json").unlink()
        path = self.service.data / "applied.json"
        path.write_text("corrupted")
        self.transition("migrate-managed", 0, code=2)
        self.assertFalse((self.service.data / "authority.json").exists())
        saved_snapshot(path, project, node="another-node")
        self.transition("migrate-managed", 0, code=2)
        saved_snapshot(path, project)
        self.transition("migrate-managed", 0)
        self.local_denied("authority mismatch")
        self.assertEqual(self.authority()["changes"][0]["state"]["nodeId"], "node-1")

    def test_corrupt_oversized_unknown_version_and_symlink_records_fail_closed(self):
        self.service.stop()
        path = self.service.data / "authority.json"
        original = path.read_bytes()
        for corrupted in (b"{", b"x" * (1024 * 1024 + 1), original.replace(b'"schemaVersion":1', b'"schemaVersion":2'),
                          original.replace(b'"mode":"local"', b'"mode":"other"')):
            path.write_bytes(corrupted)
            self.local_denied()
            self.assertEqual(path.read_bytes(), corrupted)
        path.unlink()
        target = self.directory / "authority-backup.json"
        target.write_bytes(original)
        target.chmod(0o600)
        path.symlink_to(target)
        self.local_denied("symlink")
        path.unlink()
        path.write_bytes(original)
        path.chmod(0o644)
        self.local_denied("private regular file")
        path.chmod(0o600)
        self.service.start()

    def test_maintenance_rejects_runtime_parameters_and_snapshot_outside_lock_directory(self):
        self.service.stop()
        before = (self.service.data / "authority.json").read_bytes()
        self.run_cli(["--authority-action", "release", "--management-port", "0", "--data-dir", self.service.data], 2)
        self.run_cli(["--authority-action", "enroll", "--data-dir", self.service.data,
                      "--authority-expected-generation", "1", "--authority-actor", "test", "--authority-reason", "path isolation",
                      *self.managed_identity(snapshot=self.directory / "outside.json")], 2)
        self.assertEqual((self.service.data / "authority.json").read_bytes(), before)
        self.run_cli(["--authority-action", "status", "--data-dir", self.service.data])


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--executable", type=Path, required=True)
    args, remaining = parser.parse_known_args()
    management.EXECUTABLE = args.executable.resolve()
    unittest.main(argv=[sys.argv[0], *remaining], verbosity=2)
