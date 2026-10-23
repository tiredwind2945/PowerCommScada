import importlib.util
import json
from pathlib import Path
import tempfile
import unittest

MODULE = Path(__file__).resolve().parents[1] / "compatibility.py"
SPEC = importlib.util.spec_from_file_location("product_compatibility_evidence", MODULE)
compatibility = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(compatibility)


class CompatibilityEvidenceTests(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name) / "product"
        self.framework = Path(temporary.name) / "framework"
        self.write(self.root / "CMakeLists.txt", "project(PowerCommSCADA VERSION 0.1.0)\n")
        self.framework_version("0.7.0")
        self.write(self.framework / "app/include/powercomm/app/model/projectmodel.h",
                   "quint32 schemaVersion = 6;\n")
        self.json(self.root / "contracts/forward/v1/prepare-config.schema.json", {"properties": {
            "protocolVersion": {"const": "1"}, "schemaVersion": {"const": 1},
            "modelSchemaVersion": {"const": 6}}})
        self.row = {"id": "matched", "scadaVersion": "0.1.0", "forwarderVersion": "0.1.0",
                    "frameworkAppVersion": "0.7.0", "protocolVersion": "1",
                    "messageSchemaVersion": 1, "modelSchemaVersion": 6,
                    "upgradePolicy": "matched-release", "requiresExplicitAuthorityMigration": True}
        dependencies = {}
        for directory, field in compatibility._SHARED.items():
            package = {"name": "@powercomm/" + directory, "version": "1.0.0"}
            if directory == "point-ui":
                package["peerDependencies"] = {"@powercomm/binding-ui": "1.0.0"}
            self.json(self.root / "web/shared" / directory / "package.json", package)
            filenames = ("browser.js", "index.mjs", "fields.schema.json") if directory == "communication-inputs" else ("index.jsx", "model.mjs", "style.css")
            for name in filenames:
                self.write(self.root / "web/shared" / directory / name, "{}\n")
            dependencies[package["name"]] = "file:../shared/" + directory
            self.row[field] = "1.0.0"
        self.json(self.root / "web/forward/package.json", {"dependencies": dependencies})
        self.json(self.root / "contracts/compatibility/matrix.json",
                  {"schemaVersion": 1, "combinations": [self.row]})
        selection = {"matrixId": "matched", **{field: "1.0.0" for field in compatibility._SHARED.values()},
                     **compatibility._CHECKER.digests(self.root)}
        self.json(self.root / "packaging/forward/dependencies.lock.json", {"compatibility": selection})

    def write(self, path, content):
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(content)

    def json(self, path, value):
        self.write(path, json.dumps(value))

    def framework_version(self, version):
        self.write(self.framework / "app/CMakeLists.txt", f"project(PowerCommApp VERSION {version})\n")

    def evidence(self, allow=False):
        return compatibility.compatibility_evidence(self.root, self.framework, allow_development=allow)

    def test_strict_match_preserves_checker_evidence(self):
        report = self.evidence()
        self.assertEqual(report["status"], "verified")
        self.assertTrue(report["releaseCompatibilityVerified"])
        self.assertEqual(report["lockedMatrixId"], "matched")
        self.assertEqual(report["forwardContractSha256"], compatibility._CHECKER.digests(self.root)["forwardContractSha256"])

    def test_version_mismatch_requires_explicit_opt_in(self):
        self.framework_version("0.8.0")
        with self.assertRaisesRegex(ValueError, "frameworkAppVersion mismatch"):
            self.evidence()
        report = self.evidence(True)
        self.assertEqual(report["status"], "development-evidence")
        self.assertFalse(report["releaseCompatibilityVerified"])
        self.assertEqual(report["strictFailure"], "frameworkAppVersion mismatch")
        self.assertNotIn(str(self.root), report["strictFailure"])
        self.assertEqual(report["observed"]["frameworkAppVersion"], "0.8.0")
        self.assertEqual(report["observed"]["modelSchemaVersion"], 6)
        self.assertEqual(set(report["currentInputDigests"]), compatibility._DIGESTS)

    def test_changed_digest_is_recorded_without_altering_lock(self):
        lock = self.root / "packaging/forward/dependencies.lock.json"
        original = lock.read_bytes()
        self.json(self.root / "contracts/forward/v1/extra.json", {"new": True})
        report = self.evidence(True)
        self.assertEqual(report["strictFailure"], "forwardContractSha256 mismatch")
        self.assertEqual(report["currentInputDigests"], compatibility._CHECKER.digests(self.root))
        self.assertFalse(report["releaseCompatibilityVerified"])
        self.assertEqual(lock.read_bytes(), original)

    def test_product_version_change_is_observed(self):
        self.write(self.root / "CMakeLists.txt", "project(PowerCommSCADA VERSION 0.2.0)\n")
        report = self.evidence(True)
        self.assertEqual(report["observed"]["scadaVersion"], "0.2.0")
        self.assertEqual(report["observed"]["forwarderVersion"], "0.2.0")

    def test_opt_in_does_not_bypass_model_mismatch(self):
        self.framework_version("0.8.0")
        self.write(self.framework / "app/include/powercomm/app/model/projectmodel.h",
                   "quint32 schemaVersion = 7;\n")
        with self.assertRaisesRegex(ValueError, "does not match PrepareConfig"):
            self.evidence(True)

    def test_opt_in_does_not_bypass_wrong_local_dependency(self):
        self.framework_version("0.8.0")
        path = self.root / "web/forward/package.json"
        value = json.loads(path.read_text())
        value["dependencies"]["@powercomm/point-ui"] = "file:../other/point-ui"
        self.json(path, value)
        with self.assertRaisesRegex(ValueError, "selected local dependency"):
            self.evidence(True)

    def test_opt_in_does_not_bypass_binding_peer_mismatch(self):
        self.framework_version("0.8.0")
        path = self.root / "web/shared/point-ui/package.json"
        value = json.loads(path.read_text())
        value["peerDependencies"]["@powercomm/binding-ui"] = "2.0.0"
        self.json(path, value)
        with self.assertRaisesRegex(ValueError, "actual binding package"):
            self.evidence(True)

    def test_opt_in_rejects_invalid_wire_types_and_versions(self):
        self.framework_version("0.8.0")
        path = self.root / "contracts/forward/v1/prepare-config.schema.json"
        original = json.loads(path.read_text())
        for key, invalid in (("protocolVersion", 1), ("protocolVersion", "2"),
                             ("schemaVersion", True), ("schemaVersion", 2)):
            value = json.loads(json.dumps(original))
            value["properties"][key]["const"] = invalid
            self.json(path, value)
            with self.assertRaisesRegex(ValueError, "current wire"):
                self.evidence(True)

    def test_opt_in_rejects_malformed_json_after_version_mismatch(self):
        self.framework_version("0.8.0")
        self.write(self.root / "web/shared/point-ui/package.json", "{broken")
        with self.assertRaises(json.JSONDecodeError):
            self.evidence(True)

    def test_opt_in_rejects_unknown_matrix_selection(self):
        self.framework_version("0.8.0")
        path = self.root / "packaging/forward/dependencies.lock.json"
        value = json.loads(path.read_text())
        value["compatibility"]["matrixId"] = "unreviewed"
        self.json(path, value)
        with self.assertRaisesRegex(ValueError, "Unknown or ambiguous"):
            self.evidence(True)


if __name__ == "__main__":
    unittest.main()
