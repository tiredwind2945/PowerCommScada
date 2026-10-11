import json
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from build_linux_package import (validate_build_origin, assert_unchanged_sources, source_state,
                                 check_product_compatibility, validate_committed_product_sources, release_eligibility,
                                 SCADA_COMPATIBILITY_INPUTS, SCADA_SHARED_WEB_INPUTS)


class BuildProvenanceTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.build = self.root / "build"
        self.build.mkdir()

    def cache(self, home, kind="Release", profile="FORWARD"):
        (self.build / "CMakeCache.txt").write_text(
            f"CMAKE_HOME_DIRECTORY:INTERNAL={home}\nCMAKE_BUILD_TYPE:STRING={kind}\n"
            f"POWERCOMM_PRODUCT_PROFILE:STRING={profile}\n")

    def test_rejects_binary_from_other_checkout(self):
        self.cache(self.root / "other")
        with self.assertRaisesRegex(ValueError, "different PowerCommSCADA"):
            validate_build_origin(self.root, self.build, False)

    def test_release_rejects_debug_build(self):
        self.cache(self.root, "Debug")
        with self.assertRaisesRegex(ValueError, "Release CMake"):
            validate_build_origin(self.root, self.build, True)
        validate_build_origin(self.root, self.build, False)

    def test_accepts_matching_forward_and_complete_scada_release_builds(self):
        for profile in ("FORWARD", "SCADA"):
            with self.subTest(profile=profile):
                self.cache(self.root, profile=profile)
                validate_build_origin(self.root, self.build, True)

    def test_retired_scada_server_profile_is_rejected(self):
        self.cache(self.root, profile="SCADA_SERVER")
        with self.assertRaisesRegex(ValueError, "FORWARD or SCADA"):
            validate_build_origin(self.root, self.build, False)

    def test_compatibility_gate_rejects_missing_checker(self):
        with self.assertRaisesRegex(ValueError, "no compatibility checker"):
            check_product_compatibility(self.root, self.root)

    def test_compatibility_gate_propagates_rejection(self):
        checker = self.root / "contracts/compatibility/verify_compatibility.py"
        checker.parent.mkdir(parents=True)
        checker.write_text("raise SystemExit('incompatible protocol/model')\n")
        with self.assertRaises(subprocess.CalledProcessError) as result:
            check_product_compatibility(self.root, self.root)
        self.assertIn("incompatible protocol/model", result.exception.output)

    def test_development_compatibility_uses_selected_worktree(self):
        checker = self.root / "contracts/compatibility/verify_compatibility.py"
        checker.parent.mkdir(parents=True)
        compatibility = {"matrixId": "development", "sharedPointUiVersion": "1.0.0",
                         "sharedPointUiSha256": "a" * 64, "sharedBindingUiVersion": "1.0.0",
                         "sharedBindingUiSha256": "b" * 64}
        checker.write_text("import json\nprint(json.dumps(" + repr(compatibility) + "))\n")
        self.assertEqual(check_product_compatibility(self.root, self.root),
                         compatibility)

    def test_rejects_source_change_during_build(self):
        repo = self.root / "repo"
        repo.mkdir()
        subprocess.run(["git", "init", "-q", str(repo)], check=True)
        def git(*args):
            subprocess.run(["git", "-C", str(repo), *args], check=True, capture_output=True)
        (repo / "source.cpp").write_text("before")
        git("add", "source.cpp")
        git("-c", "user.name=Test", "-c", "user.email=test@example.invalid",
            "commit", "-qm", "initial")
        expected = {"forwarder": source_state(repo)}
        assert_unchanged_sources({"forwarder": repo}, expected)
        (repo / "source.cpp").write_text("after")
        with self.assertRaisesRegex(ValueError, "Source state changed"):
            assert_unchanged_sources({"forwarder": repo}, expected)


class CommittedProductSourcesTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        root = Path(self.temp.name)
        self.scada = root / "scada"
        self.scada.mkdir()
        (self.scada / "web/forward").mkdir(parents=True)
        (self.scada / "web/forward/package.json").write_text(json.dumps({
            "dependencies": {name: "file:../shared/" + name.split("/")[-1]
                             for name in SCADA_SHARED_WEB_INPUTS},
        }))
        self.git("init", "-q")
        (self.scada / "README.md").write_text("Initial source\n")
        self.initial = self.commit()

    def git(self, *args):
        return subprocess.check_output(["git", "-C", str(self.scada), *args], text=True).strip()

    def commit(self):
        self.git("add", ".")
        self.git("-c", "user.name=Test", "-c", "user.email=test@example.invalid",
                 "commit", "-qm", "Test source")
        return self.git("rev-parse", "HEAD")

    def add_release_inputs(self):
        names = [*SCADA_COMPATIBILITY_INPUTS, "packaging/forward/dependencies.lock.json",
                 "server/forward/CMakeLists.txt", "web/forward/package-lock.json",
                 "contracts/forward/management/v1/openapi.json",
                 "contracts/forward/management/v1/events.schema.json"]
        for package, files in SCADA_SHARED_WEB_INPUTS.items():
            names.extend("web/shared/" + package.split("/")[-1] + "/" + name for name in files)
        for name in names:
            path = self.scada / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text("{}\n" if name.endswith(".json") else "// fixture\n")

    def validate(self, revision):
        validate_committed_product_sources(self.scada, revision)

    def test_worktree_files_do_not_satisfy_incomplete_lock(self):
        self.add_release_inputs()
        with self.assertRaisesRegex(ValueError, "Product commit.*lacks required release files") as error:
            self.validate(self.initial)
        self.assertIn("contracts/compatibility/verify_compatibility.py", str(error.exception))
        self.assertIn("web/shared/channel-ui/package.json", str(error.exception))
        self.assertIn("web/shared/point-ui/package.json", str(error.exception))
        self.assertIn("web/shared/binding-ui/package.json", str(error.exception))
        self.assertIn("git -C", str(error.exception))

    def test_newer_commit_does_not_satisfy_older_lock(self):
        self.add_release_inputs()
        complete = self.commit()
        self.validate(complete)
        with self.assertRaisesRegex(ValueError, "Working-tree files cannot satisfy the committed release input check"):
            self.validate(self.initial)

    def test_complete_locked_commit_passes(self):
        self.add_release_inputs()
        self.validate(self.commit())

    def test_missing_package_runtime_file_is_rejected(self):
        self.add_release_inputs()
        (self.scada / "web/shared/channel-ui/style.css").unlink()
        with self.assertRaisesRegex(ValueError, "web/shared/channel-ui/style.css"):
            self.validate(self.commit())

    def test_point_ui_worktree_and_newer_commit_cannot_fill_older_lock(self):
        self.add_release_inputs()
        for name in SCADA_SHARED_WEB_INPUTS["@powercomm/point-ui"]:
            (self.scada / "web/shared/point-ui" / name).unlink()
        older = self.commit()
        self.add_release_inputs()
        with self.assertRaisesRegex(ValueError, "Working-tree files cannot satisfy the committed release input check") as error:
            self.validate(older)
        for name in SCADA_SHARED_WEB_INPUTS["@powercomm/point-ui"]:
            self.assertIn("web/shared/point-ui/" + name, str(error.exception))
        self.validate(self.commit())
        with self.assertRaisesRegex(ValueError, "web/shared/point-ui/package.json"):
            self.validate(older)

    def test_each_point_ui_runtime_file_is_required_in_locked_commit(self):
        self.add_release_inputs()
        for name in SCADA_SHARED_WEB_INPUTS["@powercomm/point-ui"]:
            with self.subTest(name=name):
                path = self.scada / "web/shared/point-ui" / name
                original = path.read_text()
                path.unlink()
                with self.assertRaises(ValueError) as error:
                    self.validate(self.commit())
                self.assertIn("web/shared/point-ui/" + name, str(error.exception))
                path.write_text(original)

    def test_point_ui_symlink_is_not_a_locked_regular_file(self):
        self.add_release_inputs()
        style = self.scada / "web/shared/point-ui/style.css"
        style.unlink()
        style.symlink_to("model.mjs")
        with self.assertRaisesRegex(ValueError, "web/shared/point-ui/style.css"):
            self.validate(self.commit())

    def test_binding_ui_worktree_and_newer_commit_cannot_fill_older_lock(self):
        self.add_release_inputs()
        for name in SCADA_SHARED_WEB_INPUTS["@powercomm/binding-ui"]:
            (self.scada / "web/shared/binding-ui" / name).unlink()
        older = self.commit()
        self.add_release_inputs()
        with self.assertRaisesRegex(ValueError, "Working-tree files cannot satisfy the committed release input check") as error:
            self.validate(older)
        for name in SCADA_SHARED_WEB_INPUTS["@powercomm/binding-ui"]:
            self.assertIn("web/shared/binding-ui/" + name, str(error.exception))
        self.validate(self.commit())
        with self.assertRaisesRegex(ValueError, "web/shared/binding-ui/package.json"):
            self.validate(older)

    def test_each_binding_ui_runtime_file_is_required_in_locked_commit(self):
        self.add_release_inputs()
        for name in SCADA_SHARED_WEB_INPUTS["@powercomm/binding-ui"]:
            with self.subTest(name=name):
                path = self.scada / "web/shared/binding-ui" / name
                original = path.read_text()
                path.unlink()
                with self.assertRaises(ValueError) as error:
                    self.validate(self.commit())
                self.assertIn("web/shared/binding-ui/" + name, str(error.exception))
                path.write_text(original)

    def test_binding_ui_symlink_is_not_a_locked_regular_file(self):
        self.add_release_inputs()
        style = self.scada / "web/shared/binding-ui/style.css"
        style.unlink()
        style.symlink_to("model.mjs")
        with self.assertRaisesRegex(ValueError, "web/shared/binding-ui/style.css"):
            self.validate(self.commit())

    def test_symlink_is_not_a_locked_regular_file(self):
        self.add_release_inputs()
        style = self.scada / "web/shared/channel-ui/style.css"
        style.unlink()
        style.symlink_to("model.mjs")
        with self.assertRaisesRegex(ValueError, "web/shared/channel-ui/style.css"):
            self.validate(self.commit())

    def test_unavailable_locked_commit_is_rejected(self):
        with self.assertRaisesRegex(ValueError, "Product commit.*is unavailable"):
            self.validate("f" * 40)

    def test_development_migration_cannot_be_promoted_by_clean_git(self):
        sources = {"product": {"dirty": False, "revision": "b" * 40},
                   "framework": {"dirty": False, "revision": "a" * 40}}
        lock = {"frameworkRevision": "a" * 40, "releaseBaseline": "development-migration"}
        self.assertFalse(release_eligibility(lock, sources))
        lock["releaseBaseline"] = "reviewed"
        self.assertTrue(release_eligibility(lock, sources))
        sources["framework"]["revision"] = "c" * 40
        self.assertFalse(release_eligibility(lock, sources))
        sources["framework"]["revision"] = "a" * 40
        sources["product"]["dirty"] = True
        self.assertFalse(release_eligibility(lock, sources))


if __name__ == "__main__":
    unittest.main()
