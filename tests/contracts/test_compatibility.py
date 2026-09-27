import importlib.util
import json
from pathlib import Path
import shutil
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
spec = importlib.util.spec_from_file_location("compatibility", ROOT / "contracts/compatibility/verify_compatibility.py")
compatibility = importlib.util.module_from_spec(spec)
spec.loader.exec_module(compatibility)


class CompatibilityTests(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        parent = Path(temporary.name)
        self.scada = parent / "powercommscada"
        self.forward = parent / "powercommforwarder"
        self.framework = parent / "powercommframework"
        for path in ["contracts/forward/v1", "contracts/compatibility", "web/shared/communication-inputs"]:
            shutil.copytree(ROOT / path, self.scada / path)
        shutil.copyfile(ROOT / "CMakeLists.txt", self.scada / "CMakeLists.txt")
        self.write(self.forward / "CMakeLists.txt", "project(PowerCommForwarder VERSION 0.1.0 LANGUAGES CXX)")
        self.write(self.framework / "app/CMakeLists.txt", "project(PowerCommApp VERSION 0.7.0 LANGUAGES CXX)")
        self.write(self.framework / "app/include/powercomm/app/model/projectmodel.h", "quint32 schemaVersion = 6;")
        self.write_json(self.forward / "web/package.json", {"dependencies": {
            "@powercomm/communication-inputs": "file:../../powercommscada/web/shared/communication-inputs"}})
        self.lock = {"compatibility": {"matrixId": "scada-0.1-forward-0.1-app-0.7-model6",
                     "sharedWebVersion": "1.0.0", **compatibility.digests(self.scada)}}
        self.write_json(self.forward / "packaging/dependencies.lock.json", self.lock)

    def write(self, path, text):
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8")

    def write_json(self, path, value):
        self.write(path, json.dumps(value))

    def verify(self):
        return compatibility.verify(self.scada, self.forward, self.framework)

    def test_matching_combination_reports_bounded_upgrade_policy(self):
        result = self.verify()
        self.assertEqual(result["upgradePolicy"], "matched-release")
        self.assertEqual(result["modelSchemaVersion"], 6)
        self.assertTrue(result["requiresExplicitAuthorityMigration"])

    def test_model_upgrade_requires_explicit_matrix_change(self):
        self.write(self.framework / "app/include/powercomm/app/model/projectmodel.h", "quint32 schemaVersion = 7;")
        with self.assertRaisesRegex(ValueError, "Framework model schema mismatch"):
            self.verify()

    def test_app_package_upgrade_requires_explicit_matrix_change(self):
        self.write(self.framework / "app/CMakeLists.txt", "project(PowerCommApp VERSION 0.8.0 LANGUAGES CXX)")
        with self.assertRaisesRegex(ValueError, "frameworkAppVersion mismatch"):
            self.verify()

    def test_protocol_change_is_not_hidden_by_same_product_version(self):
        path = self.scada / "contracts/forward/v1/prepare-config.schema.json"
        schema = json.loads(path.read_text())
        schema["properties"]["protocolVersion"]["const"] = "2"
        self.write_json(path, schema)
        with self.assertRaisesRegex(ValueError, "wire protocol mismatch"):
            self.verify()

    def test_example_edit_invalidates_contract_digest(self):
        path = self.scada / "contracts/forward/v1/examples/forward-hello.json"
        self.write(path, path.read_text() + "\n")
        with self.assertRaisesRegex(ValueError, "forwardContractSha256 mismatch"):
            self.verify()

    def test_same_version_shared_code_edit_invalidates_digest(self):
        path = self.scada / "web/shared/communication-inputs/browser.js"
        self.write(path, path.read_text() + "\n// changed\n")
        with self.assertRaisesRegex(ValueError, "sharedWebSha256 mismatch"):
            self.verify()

    def test_unknown_combination_is_not_guessed(self):
        self.lock["compatibility"]["matrixId"] = "unknown"
        self.write_json(self.forward / "packaging/dependencies.lock.json", self.lock)
        with self.assertRaisesRegex(ValueError, "Unknown or ambiguous"):
            self.verify()

    def test_wrong_shared_checkout_is_rejected(self):
        self.write_json(self.forward / "web/package.json", {"dependencies": {
            "@powercomm/communication-inputs": "file:../../other-scada/web/shared/communication-inputs"}})
        with self.assertRaisesRegex(ValueError, "selected SCADA checkout"):
            self.verify()

    def test_symlink_cannot_escape_compatibility_bundle(self):
        path = self.scada / "contracts/forward/v1/escaped.json"
        path.symlink_to(self.framework / "app/CMakeLists.txt")
        with self.assertRaisesRegex(ValueError, "regular file"):
            self.verify()


if __name__ == "__main__":
    unittest.main()
