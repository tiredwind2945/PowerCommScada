import hashlib
import io
import json
from pathlib import Path
import sys
import tarfile
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import deploy


def structural_verifier(path):
    return deploy.verify_package(path, check_runtime=False)


class Controller:
    def __init__(self, start=None, stop=None):
        self.calls = []
        self.on_start = start
        self.on_stop = stop

    def start(self):
        self.calls.append("start")
        if self.on_start:
            self.on_start()

    def stop(self):
        self.calls.append("stop")
        if self.on_stop:
            self.on_stop()


class DeploymentTests(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory()
        self.addCleanup(self.temporary.cleanup)
        self.root = Path(self.temporary.name)
        self.prefix = self.root / "installation"
        self.data = self.root / "state"
        self.data.mkdir(mode=0o700)
        (self.data / "config.json").write_text("old configuration")
        self.old = self.package("old")
        self.new = self.package("new")

    def package(self, identity):
        package = self.root / ("package-" + identity)
        package.mkdir()
        manifest = {"schemaVersion": 1, "product": "PowerCommForwarder", "packageId": identity, "files": {}}
        for name in deploy.REQUIRED_FILES:
            path = package / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(identity + ":" + name)
            path.chmod(0o755 if name.startswith("bin/") else 0o644)
            manifest["files"][name] = {"sha256": hashlib.sha256(path.read_bytes()).hexdigest(),
                                       "size": path.stat().st_size, "executable": bool(path.stat().st_mode & 0o111)}
        (package / "manifest.json").write_text(json.dumps(manifest))
        return package

    def run_action(self, action, package=None, controller=None, health=lambda: None):
        return deploy.deploy(action, self.prefix, self.data, package, controller, health, structural_verifier)

    def install(self):
        self.run_action("install", self.old)

    def test_install_is_offline_and_keeps_data(self):
        result = self.run_action("install", self.old)
        self.assertFalse(result["serviceStarted"])
        self.assertEqual(deploy.current_release(self.prefix).name, "old")
        self.assertEqual((self.data / "config.json").read_text(), "old configuration")

    def test_incomplete_web_bundle_is_rejected(self):
        (self.new / "web/index.html").unlink()
        with self.assertRaisesRegex(ValueError, "Missing"):
            self.run_action("install", self.new)
        self.assertIsNone(deploy.current_release(self.prefix))

    def test_changed_file_is_rejected_before_service_stop(self):
        self.install()
        (self.new / "web/index.html").write_text("modified")
        controller = Controller()
        with self.assertRaises(ValueError):
            self.run_action("upgrade", self.new, controller)
        self.assertEqual(controller.calls, [])
        self.assertEqual(deploy.current_release(self.prefix).name, "old")

    def test_unknown_file_and_package_symlink_are_rejected(self):
        (self.new / "extra").write_text("not covered")
        with self.assertRaisesRegex(ValueError, "not covered"):
            structural_verifier(self.new)
        (self.new / "extra").unlink()
        (self.new / "extra").symlink_to(self.data)
        with self.assertRaisesRegex(ValueError, "regular files"):
            structural_verifier(self.new)

    def test_upgrade_backs_up_before_new_service_starts(self):
        self.install()
        controller = Controller(start=lambda: (self.data / "config.json").write_text("new schema"))
        result = self.run_action("upgrade", self.new, controller)
        self.assertEqual(controller.calls, ["stop", "start"])
        self.assertEqual(deploy.current_release(self.prefix).name, "new")
        self.assertEqual((self.prefix / "backups" / result["id"] / "data/config.json").read_text(), "old configuration")
        self.assertEqual((self.data / "config.json").read_text(), "new schema")
        self.assertFalse((self.prefix / "pending-upgrade.json").exists())

    def test_failed_readiness_restores_old_binary_and_data(self):
        self.install()
        calls = []
        def health():
            calls.append("health")
            if len(calls) == 1:
                raise RuntimeError("new service failed readiness")
        def start():
            if deploy.current_release(self.prefix).name == "new":
                (self.data / "config.json").write_text("incompatible migration")
        controller = Controller(start=start)
        with self.assertRaisesRegex(RuntimeError, "new service failed"):
            self.run_action("upgrade", self.new, controller, health)
        self.assertEqual(controller.calls, ["stop", "start", "stop", "start"])
        self.assertEqual(deploy.current_release(self.prefix).name, "old")
        self.assertEqual((self.data / "config.json").read_text(), "old configuration")
        failed = json.loads((self.prefix / "last-failed-upgrade.json").read_text())
        self.assertEqual((Path(failed["displacedData"]) / "config.json").read_text(), "incompatible migration")

    def test_failed_backup_never_switches_release(self):
        self.install()
        controller = Controller()
        with patch.object(deploy, "copy_data", side_effect=OSError("disk full")):
            with self.assertRaisesRegex(OSError, "disk full"):
                self.run_action("upgrade", self.new, controller)
        self.assertEqual(deploy.current_release(self.prefix).name, "old")
        self.assertEqual((self.data / "config.json").read_text(), "old configuration")
        self.assertFalse((self.prefix / "pending-upgrade.json").exists())

    def test_interrupted_upgrade_can_recover(self):
        self.install()
        def crash():
            (self.data / "config.json").write_text("partially migrated")
            raise KeyboardInterrupt()
        with self.assertRaises(KeyboardInterrupt):
            self.run_action("upgrade", self.new, Controller(start=crash))
        self.assertTrue((self.prefix / "pending-upgrade.json").exists())
        with self.assertRaisesRegex(ValueError, "requires recover"):
            self.run_action("upgrade", self.new, Controller())
        self.run_action("recover", controller=Controller())
        self.assertEqual(deploy.current_release(self.prefix).name, "old")
        self.assertEqual((self.data / "config.json").read_text(), "old configuration")

    def test_failed_recovery_keeps_transaction_for_retry(self):
        self.install()
        def reject():
            raise RuntimeError("not ready")
        with self.assertRaisesRegex(RuntimeError, "not ready"):
            self.run_action("upgrade", self.new, Controller(), reject)
        self.assertTrue((self.prefix / "pending-upgrade.json").exists())
        self.run_action("recover", controller=Controller())
        self.assertFalse((self.prefix / "pending-upgrade.json").exists())

    def test_explicit_rollback_restores_saved_configuration(self):
        self.install()
        self.run_action("upgrade", self.new, Controller())
        (self.data / "config.json").write_text("edited after upgrade")
        self.run_action("rollback", controller=Controller())
        self.assertEqual(deploy.current_release(self.prefix).name, "old")
        self.assertEqual((self.data / "config.json").read_text(), "old configuration")
        with self.assertRaisesRegex(ValueError, "does not match"):
            self.run_action("rollback", controller=Controller())

    def test_corrupt_backup_is_rejected_without_overwriting_current_data(self):
        self.install()
        result = self.run_action("upgrade", self.new, Controller())
        (self.data / "config.json").write_text("current data")
        (self.prefix / "backups" / result["id"] / "data/config.json").write_text("corrupted backup")
        with self.assertRaisesRegex(ValueError, "checksum"):
            self.run_action("rollback", controller=Controller())
        self.assertEqual(deploy.current_release(self.prefix).name, "new")
        self.assertEqual((self.data / "config.json").read_text(), "current data")
        self.assertTrue((self.prefix / "pending-upgrade.json").exists())

    def test_parent_traversal_in_deployment_path_is_refused(self):
        with self.assertRaisesRegex(ValueError, "unsafe deployment path"):
            deploy.deploy("install", self.prefix / ".." / "other", self.data, self.old,
                          verifier=structural_verifier)

    def test_existing_unowned_prefix_is_refused(self):
        self.prefix.mkdir()
        (self.prefix / "user-file").write_text("preserve me")
        with self.assertRaisesRegex(ValueError, "does not belong"):
            self.run_action("install", self.old)
        self.assertEqual((self.prefix / "user-file").read_text(), "preserve me")

    def test_data_cannot_be_inside_installation(self):
        with self.assertRaisesRegex(ValueError, "must be separate"):
            deploy.deploy("install", self.prefix, self.prefix / "data", self.old, verifier=structural_verifier)

    def test_symlink_data_directory_is_refused(self):
        alias = self.root / "data-link"
        alias.symlink_to(self.data)
        with self.assertRaisesRegex(ValueError, "unsafe deployment path"):
            deploy.deploy("install", self.prefix, alias, self.old, verifier=structural_verifier)

    def test_archive_traversal_and_links_are_refused(self):
        for name, kind in (("../outside", tarfile.REGTYPE), ("link", tarfile.SYMTYPE), ("link", tarfile.LNKTYPE)):
            with self.subTest(name=name, kind=kind):
                archive_path = self.root / "invalid.tar.gz"
                with tarfile.open(archive_path, "w:gz") as archive:
                    entry = tarfile.TarInfo(name)
                    entry.type = kind
                    entry.linkname = "/etc/passwd"
                    archive.addfile(entry, io.BytesIO())
                destination = self.root / ("extract-" + str(kind))
                destination.mkdir(exist_ok=True)
                with self.assertRaisesRegex(ValueError, "Unsafe"):
                    deploy.extract_package(archive_path, destination)

    def test_health_probe_refuses_remote_hosts(self):
        with self.assertRaisesRegex(ValueError, "loopback"):
            deploy.wait_ready("https://example.test/api/v1/health/ready", timeout=0)


if __name__ == "__main__":
    unittest.main()


class ManagedReadinessTests(unittest.TestCase):
    @patch("deploy.subprocess.check_output")
    def test_notify_ready_accepts_without_http(self, show):
        show.return_value = "Type=notify\nActiveState=active\nSubState=running\nResult=success\nMainPID=123\n"
        with patch("deploy.wait_ready", side_effect=AssertionError("Unexpected HTTP")):
            deploy.SystemdController("managed.service").wait_ready()

    @patch("deploy.subprocess.check_output")
    def test_simple_active_is_not_ready_proof(self, show):
        show.return_value = "Type=simple\nActiveState=active\nSubState=running\nResult=success\nMainPID=123\n"
        with self.assertRaisesRegex(ValueError, "Type=notify"):
            deploy.SystemdController("managed.service").wait_ready()

    @patch("deploy.subprocess.check_output")
    def test_failed_and_still_activating_do_not_pass(self, show):
        show.return_value = "Type=notify\nActiveState=failed\nResult=exit-code\nMainPID=0\n"
        with self.assertRaisesRegex(RuntimeError, "failed before"):
            deploy.SystemdController("managed.service").wait_ready()
        show.return_value = "Type=notify\nActiveState=activating\nSubState=start\nMainPID=123\n"
        with patch("deploy.time.sleep"):
            with self.assertRaisesRegex(RuntimeError, "readiness check failed"):
                deploy.SystemdController("managed.service").wait_ready(timeout=.01)
