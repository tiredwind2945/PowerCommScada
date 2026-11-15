import importlib.util
import hashlib
import contextlib
import io
from pathlib import Path
import sys
import tempfile
import unittest

DIRECTORY = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(DIRECTORY))
spec = importlib.util.spec_from_file_location("unified_product_builder", DIRECTORY / "build_linux_package.py")
builder = importlib.util.module_from_spec(spec)
spec.loader.exec_module(builder)


class BuildOriginTests(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory()
        self.addCleanup(self.temporary.cleanup)
        self.root = Path(self.temporary.name)
        self.build = self.root / "build"
        self.build.mkdir()

    def cache(self, *lines):
        (self.build / "CMakeCache.txt").write_text(
            f"CMAKE_HOME_DIRECTORY:INTERNAL={self.root}\n" + "\n".join(lines) + "\n")

    def test_formal_release_is_blocked_until_login_policy_is_reviewed(self):
        stderr = io.StringIO()
        with contextlib.redirect_stderr(stderr), self.assertRaises(SystemExit):
            builder.main(["--build-dir", str(self.build), "--release"])
        self.assertIn("pre-release non-expiring login policy", stderr.getvalue())

    def test_installer_checksum_and_sidecar_do_not_overwrite(self):
        installer = self.root / 'installer.pyz'
        installer.write_bytes(b'installer content')
        expected = hashlib.sha256(installer.read_bytes()).hexdigest()
        self.assertEqual(builder.write_installer_sha256(installer), expected)
        sidecar = self.root / 'installer.pyz.sha256'
        self.assertEqual(sidecar.read_text(), expected + '  installer.pyz\n')
        with self.assertRaises(FileExistsError):
            builder.write_installer_sha256(installer)
        self.assertEqual(sidecar.read_text(), expected + '  installer.pyz\n')

    def test_unified_cache_and_explicit_release_configuration(self):
        self.cache("POWERCOMM_BUILD_LAYOUT_VERSION:INTERNAL=1", "CMAKE_BUILD_TYPE:STRING=Debug")
        builder.validate_build_origin(self.root, self.build)
        with self.assertRaisesRegex(ValueError, "Release build"):
            builder.validate_build_origin(self.root, self.build, release=True)

    def test_legacy_profile_is_rejected_even_when_layout_marker_is_present(self):
        for profile in ("FORWARD", "SCADA", ""):
            self.cache("POWERCOMM_BUILD_LAYOUT_VERSION:INTERNAL=1",
                       f"POWERCOMM_PRODUCT_PROFILE:STRING={profile}")
            with self.assertRaisesRegex(ValueError, "Legacy product profile"):
                builder.validate_build_origin(self.root, self.build)

    def test_cache_cannot_claim_another_checkout(self):
        self.cache("POWERCOMM_BUILD_LAYOUT_VERSION:INTERNAL=1")
        with self.assertRaisesRegex(ValueError, "another product checkout"):
            builder.validate_build_origin(self.root / "other", self.build)

    def test_missing_layout_is_not_a_unified_build(self):
        self.cache("CMAKE_BUILD_TYPE:STRING=Release")
        with self.assertRaisesRegex(ValueError, "POWERCOMM_BUILD_LAYOUT_VERSION"):
            builder.validate_build_origin(self.root, self.build)

    def test_mysql_driver_is_required_for_scada_without_host_fallback(self):
        self.cache("POWERCOMMSCADA_QT_SQL_PLUGIN_PATH:PATH=")
        with self.assertRaisesRegex(ValueError, "Missing Qt SQL driver"):
            builder.plugin_path(self.root, self.build, self.root / "qt", "libqsqlmysql.so")

    def test_clean_debug_or_normal_packages_never_claim_release_eligibility(self):
        lock = {"releaseBaseline": "reviewed", "frameworkRevision": "locked"}
        sources = {"product": {"revision": "product", "dirty": False},
                   "framework": {"revision": "locked", "dirty": False}}
        for configuration, requested, development in (("Debug", True, False),
                                                       ("Release", False, False),
                                                       ("Release", True, True)):
            self.assertFalse(builder.release_eligibility(lock, sources, configuration, requested, development))
        self.assertTrue(builder.release_eligibility(lock, sources, "Release", True, False))

    def test_release_gate_keeps_exact_framework_and_clean_source_requirements(self):
        lock = {"releaseBaseline": "reviewed", "frameworkRevision": "locked"}
        for revision, dirty in (("other", False), ("locked", True)):
            sources = {"product": {"revision": "product", "dirty": False},
                       "framework": {"revision": revision, "dirty": dirty}}
            self.assertFalse(builder.release_eligibility(lock, sources, "Release", True, False))

    def test_development_framework_patch_is_pinned_to_base_and_content(self):
        lock = dict(frameworkRevision='base', frameworkWorkingDiffSha256='a' * 64)
        state = dict(revision='base', workingDiffSha256='a' * 64)
        builder.validate_framework_working_input(lock, state)
        for changed in (dict(state, revision='other'), dict(state, workingDiffSha256='b' * 64)):
            with self.assertRaises(ValueError):
                builder.validate_framework_working_input(lock, changed)
        with self.assertRaises(ValueError):
            builder.validate_framework_working_input(dict(lock, frameworkWorkingDiffSha256='invalid'), state)


if __name__ == "__main__":
    unittest.main()
