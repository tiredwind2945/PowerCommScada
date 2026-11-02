import importlib.util
import os
import pwd
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest
from unittest.mock import patch

PATH = Path(__file__).resolve().parents[1] / "https_proxy.py"
spec = importlib.util.spec_from_file_location("https_proxy", PATH)
proxy = importlib.util.module_from_spec(spec)
spec.loader.exec_module(proxy)


@unittest.skipUnless(shutil.which("openssl"), "OpenSSL required")
class HttpsProxyTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.base = Path(self.tmp.name)
        self.addCleanup(self.tmp.cleanup)

    def test_self_signed_proxy_is_isolated_and_exact(self):
        result = proxy.prepare_https(self.base / "gateway", "192.0.2.10", 8443, 8000)
        self.assertEqual(result["origin"], "https://192.0.2.10:8443")
        self.assertEqual(result["certificateType"], "self-signed-evaluation")
        self.assertEqual(os.stat(result["privateKey"]).st_mode & 0o777, 0o600)
        self.assertEqual(os.stat(self.base / "gateway").st_mode & 0o777, 0o700)
        self.assertEqual(len(result["sha256"].split(":")), 32)
        config = Path(result["config"]).read_text()
        self.assertIn('listen 192.0.2.10:8443 ssl;', config)
        self.assertIn('proxy_pass http://127.0.0.1:8000;', config)
        self.assertIn('proxy_set_header Upgrade $http_upgrade;', config)
        self.assertIn('proxy_set_header Connection $connection_upgrade;', config)
        self.assertIn('if ($http_host != "192.0.2.10:8443")', config)
        self.assertNotIn('allow all', config)
        if shutil.which("nginx"):
            subprocess.run(["nginx", "-t", "-c", result["config"]], check=True)

    def test_existing_directory_not_modified(self):
        existing = self.base / "existing"
        existing.mkdir()
        (existing / "marker").write_text("keep")
        with self.assertRaises(proxy.HttpsConfigurationError):
            proxy.prepare_https(existing, "host.example")
        self.assertEqual((existing / "marker").read_text(), "keep")

    def test_supplied_certificate_validation_and_cleanup(self):
        one = proxy.prepare_https(self.base / "one", "one.example")
        two = proxy.prepare_https(self.base / "two", "two.example")
        imported = proxy.prepare_https(self.base / "imported", "one.example", certificate=one["certificate"], private_key=one["privateKey"])
        self.assertEqual(imported["certificateType"], "provided")
        self.assertEqual(imported["sha256"], one["sha256"])
        with self.assertRaises(proxy.HttpsConfigurationError):
            proxy.prepare_https(self.base / "wrong-name", "two.example", certificate=one["certificate"], private_key=one["privateKey"])
        self.assertTrue((self.base / "wrong-name").is_dir())
        with self.assertRaises(proxy.HttpsConfigurationError):
            proxy.prepare_https(self.base / "wrong-key", "one.example", certificate=one["certificate"], private_key=two["privateKey"])
        self.assertTrue((self.base / "wrong-key").is_dir())

    def test_input_rejection(self):
        for host in ("0.0.0.0", "224.0.0.1", "example.com; return 200", "https://example.com", "*.example.com", "bad_name"):
            with self.subTest(host=host), self.assertRaises(proxy.HttpsConfigurationError):
                proxy.prepare_https(self.base / "bad", host)
        for port in (True, 0, 65536, "8443"):
            with self.subTest(port=port), self.assertRaises(proxy.HttpsConfigurationError):
                proxy.prepare_https(self.base / "bad", "host.example", port)
        with self.assertRaises(proxy.HttpsConfigurationError):
            proxy.prepare_https(self.base / "bad", "host.example", certificate="x")

    def test_ipv6_authority(self):
        result = proxy.prepare_https(self.base / "ipv6", "2001:db8::1", 443)
        self.assertEqual(result["origin"], "https://[2001:db8::1]")
        self.assertIn("listen [2001:db8::1]:443 ssl;", Path(result["config"]).read_text())

    def test_symlink_components_are_rejected(self):
        actual = self.base / "actual"
        actual.mkdir()
        (self.base / "alias").symlink_to(actual, target_is_directory=True)
        with self.assertRaises(proxy.HttpsConfigurationError):
            proxy.prepare_https(self.base / "alias" / "gateway", "host.example")
        self.assertFalse((actual / "gateway").exists())
        first = proxy.prepare_https(actual / "one", "host.example")
        with self.assertRaises(proxy.HttpsConfigurationError):
            proxy.prepare_https(self.base / "two", "host.example", certificate=self.base / "alias" / "one" / "cert.pem", private_key=first["privateKey"])
        os.chmod(first["privateKey"], 0o644)
        with self.assertRaises(proxy.HttpsConfigurationError):
            proxy.prepare_https(self.base / "three", "host.example", certificate=first["certificate"], private_key=first["privateKey"])
        self.assertFalse((self.base / "three").exists())

    def test_failure_preserves_concurrently_added_content(self):
        dest = self.base / "partial"
        def fail(*args, **kwargs):
            (dest / "other-data").write_text("keep")
            raise proxy.HttpsConfigurationError("failure")
        with patch.object(proxy, "_run", side_effect=fail), self.assertRaises(proxy.HttpsConfigurationError):
            proxy.prepare_https(dest, "host.example")
        self.assertEqual((dest / "other-data").read_text(), "keep")

    @unittest.skipIf(os.geteuid() == 0, "test requires a non-root service user")
    def test_systemd_unit_checks_before_exclusive_create(self):
        info = proxy.prepare_https(self.base / "gateway", "example.com")
        fake = self.base / "nginx"
        fake.write_text("#!/bin/sh\nexit 0\n")
        fake.chmod(0o755)
        unit_dir = self.base / "units"
        unit_dir.mkdir()
        user = pwd.getpwuid(os.geteuid()).pw_name
        unit = proxy.install_systemd_service(info, nginx_path=fake, service_user=user, unit_dir=unit_dir)
        contents = unit.read_text()
        os.chmod(info["privateKey"], 0o644)
        with self.assertRaises(proxy.HttpsConfigurationError):
            proxy.install_systemd_service(info, nginx_path=fake, service_user=user, unit_dir=unit_dir, service_name="powercomm-insecure.service")
        os.chmod(info["privateKey"], 0o600)
        self.assertIn("ExecStartPre=", contents)
        self.assertIn("Restart=on-failure", contents)
        self.assertIn("NoNewPrivileges=true", contents)
        self.assertIn("User=" + user, contents)
        with self.assertRaises(proxy.HttpsConfigurationError):
            proxy.install_systemd_service(info, nginx_path=fake, service_user=user, unit_dir=unit_dir)
        self.assertEqual(unit.read_text(), contents)
        fake.write_text("#!/bin/sh\nexit 1\n")
        with self.assertRaises(proxy.HttpsConfigurationError):
            proxy.install_systemd_service(info, nginx_path=fake, service_user=user, unit_dir=unit_dir, service_name="powercomm-other.service")
        self.assertFalse((unit_dir / "powercomm-other.service").exists())
        fake.write_text("#!/bin/sh\nexit 0\n")
        Path(info["config"]).write_text("modified")
        with self.assertRaises(proxy.HttpsConfigurationError):
            proxy.install_systemd_service(info, nginx_path=fake, service_user=user, unit_dir=unit_dir, service_name="powercomm-other.service")
        self.assertFalse((unit_dir / "powercomm-other.service").exists())

    @unittest.skipIf(os.geteuid() == 0, "test requires a non-root service user")
    def test_systemd_rejects_privileged_port(self):
        info = proxy.prepare_https(self.base / "gateway", "example.com", 443)
        with self.assertRaises(proxy.HttpsConfigurationError):
            proxy.install_systemd_service(info, nginx_path="/usr/bin/true", service_user=pwd.getpwuid(os.geteuid()).pw_name, unit_dir=self.base)


if __name__ == "__main__":
    unittest.main()
