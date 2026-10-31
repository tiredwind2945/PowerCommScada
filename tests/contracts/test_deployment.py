"""Deployment contracts: component selection, safe metadata, and evidence states."""
from copy import deepcopy
import json
from pathlib import Path
import unittest

from jsonschema import Draft202012Validator, FormatChecker


ROOT = Path(__file__).resolve().parents[2]
CONTRACTS = ROOT / "contracts/deployment"


def manifest():
    return {
        "schemaVersion": 2, "product": "PowerCommSCADA", "productVersion": "0.1.0",
        "packageId": "0.1.0-development-20261023T080000Z",
        "build": {"layoutVersion": 1, "configuration": "Debug"},
        "components": ["Forward", "Scada"],
        "requiredFiles": {"Forward": ["bin/powercomm-forwarderd"],
                          "Scada": ["bin/powercommscada-server"]},
        "files": {
            "bin/powercomm-forwarderd": {"sha256": "a" * 64, "size": 123,
                                        "executable": True, "components": ["Forward"]},
            "bin/powercommscada-server": {"sha256": "b" * 64, "size": 456,
                                         "executable": True, "components": ["Scada"]},
            "bin/powercomm-product-runtime-probe": {"sha256": "c" * 64, "size": 789,
                                                   "executable": True, "components": ["Forward", "Scada"]},
        },
        "sources": {name: {"revision": "1" * 40, "dirty": True,
                            "workingDiffSha256": "2" * 64} for name in ("product", "framework")},
        "compatibility": {"status": "development-evidence", "releaseCompatibilityVerified": False,
                          "lockedMatrixId": "scada-0.1-forward-0.1-app-0.7-model6",
                          "strictFailure": "frameworkAppVersion mismatch",
                          "observed": {"scadaVersion": "0.1.0", "forwarderVersion": "0.1.0",
                                       "frameworkAppVersion": "0.8.0", "modelSchemaVersion": 6,
                                       "protocolVersion": "1", "messageSchemaVersion": 1},
                          "currentInputDigests": {name: "a" * 64 for name in (
                              "forwardContractSha256", "sharedWebSha256", "sharedChannelUiSha256",
                              "sharedPointUiSha256", "sharedBindingUiSha256")}},
        "releaseEligible": False, "releaseBaseline": "development-migration",
        "createdAt": "2026-10-23T08:00:00Z", "forwarderVersion": "0.1.0", "scadaVersion": "0.1.0",
        "apiVersion": "v1", "webVersion": "0.1.0", "webIndexSha256": "d" * 64,
        "runtimeProbe": {"Forward": "Qt 6.10.0 SQLite TLS available",
                         "Scada": "Qt 6.10.0 QMYSQL TLS available"},
        "platform": {"system": "Linux", "machine": "x86_64", "libc": ["glibc", "2.39"]},
        "systemLibraries": ["libc.so.6"], "bundledLibraries": ["libQt6Core.so.6"],
    }


def deployment():
    return {
        "schemaVersion": 1, "scenario": "forward", "role": "standalone", "components": ["Forward"],
        "packageId": "0.1.0-development", "productVersion": "0.1.0", "mode": "user",
        "prefix": "/tmp/powercomm/install", "configDir": "/tmp/powercomm/config",
        "dataDir": "/tmp/powercomm/data", "configRefs": {"forward": "/tmp/powercomm/config/forward/runtime.json"},
        "services": {"Forward": "powercomm-forwarder.service"},
        "sourceManifestSha256": "e" * 64, "installedAt": "2026-10-23T08:00:00Z",
    }


class DeploymentContracts(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.schemas = {path.name: json.loads(path.read_text(encoding="utf-8"))
                       for path in [*(CONTRACTS / "v1").glob("*.schema.json"), CONTRACTS / "v2/manifest.schema.json"]}

    def assert_contract(self, name, value, valid=True):
        schema = json.loads((CONTRACTS / "v2/plan.schema.json").read_text()) if name == "plan-v2.schema.json" else self.schemas[name]
        errors = list(Draft202012Validator(schema, format_checker=FormatChecker()).iter_errors(value))
        if valid:
            self.assertEqual(errors, [], "\n".join(error.message for error in errors))
        else:
            self.assertTrue(errors, name)

    def test_all_five_schemas_are_valid(self):
        self.assertEqual(len(self.schemas), 5)
        for schema in self.schemas.values():
            Draft202012Validator.check_schema(schema)

    def test_complete_manifest_preserves_actual_build_and_evidence(self):
        self.assert_contract("manifest.schema.json", manifest())

    def test_unified_web_contract_declaration_is_additive_and_versioned(self):
        value=manifest()
        value['build']['webHostContractVersion']='1'
        self.assert_contract('manifest.schema.json',value)
        for version in (1,'2',None):
            value['build']['webHostContractVersion']=version
            self.assert_contract('manifest.schema.json',value,False)

    def test_selected_install_manifest_retains_shared_file_and_source_digest(self):
        value = manifest()
        value["components"] = ["Forward"]
        value["requiredFiles"].pop("Scada")
        value["files"].pop("bin/powercommscada-server")
        value["files"]["bin/powercomm-product-runtime-probe"]["components"] = ["Forward"]
        value["sourceManifestSha256"] = "f" * 64
        self.assert_contract("manifest.schema.json", value)
        value.pop("sourceManifestSha256")
        self.assert_contract("manifest.schema.json", value, False)

    def test_manifest_rejects_legacy_identity_layout_and_unknown_fields(self):
        for key, value in (("schemaVersion", 1), ("product", "PowerCommForwarder"),
                           ("components", []), ("components", ["Forward", "Forward"]),
                           ("build", {"layoutVersion": 3, "configuration": "Debug"}),
                           ("build", {"layoutVersion": True, "configuration": "Debug"}),
                           ("unknownField", "unexpected")):
            with self.subTest(key=key, value=value):
                item = manifest(); item[key] = value
                self.assert_contract("manifest.schema.json", item, False)

    def test_manifest_rejects_escaping_or_ambiguous_paths(self):
        for path in ("../bad", "/absolute", "C:/drive", "bin/../bad", "bin//bad", "bin/./bad",
                     "bin\\bad", "bin/file\n", "bin/file\x00", "bin/file\x7f", "bin/"):
            with self.subTest(path=path):
                item = manifest()
                item["files"][path] = item["files"].pop("bin/powercomm-forwarderd")
                self.assert_contract("manifest.schema.json", item, False)

    def test_manifest_rejects_bad_digest_size_owner_or_probe_shape(self):
        for field, value in (("sha256", "a" * 64 + "\n"), ("size", -1),
                             ("size", True), ("components", ["Unknown"]), ("executable", "yes")):
            with self.subTest(field=field):
                item = manifest(); item["files"]["bin/powercomm-forwarderd"][field] = value
                self.assert_contract("manifest.schema.json", item, False)
        item = manifest(); item["runtimeProbe"] = "legacy scalar"
        self.assert_contract("manifest.schema.json", item, False)

    def test_development_evidence_cannot_claim_release_eligibility(self):
        item = manifest(); item["releaseEligible"] = True
        self.assert_contract("manifest.schema.json", item, False)
        item = manifest(); item["compatibility"]["releaseCompatibilityVerified"] = True
        self.assert_contract("manifest.schema.json", item, False)

    def test_verified_evidence_requires_verified_flag(self):
        item = manifest(); item["compatibility"]["status"] = "verified"
        self.assert_contract("manifest.schema.json", item, False)
        item["compatibility"]["releaseCompatibilityVerified"] = True
        self.assert_contract("manifest.schema.json", item)

    def test_release_eligibility_requires_release_configuration(self):
        item = manifest()
        item["compatibility"].update(status="verified", releaseCompatibilityVerified=True)
        item["releaseEligible"] = True
        self.assert_contract("manifest.schema.json", item, False)
        item["build"]["configuration"] = "Release"
        self.assert_contract("manifest.schema.json", item)

    def test_all_supported_scenario_role_selections(self):
        for scenario, role, components in (("forward", "standalone", ["Forward"]),
                ("auxiliary", "combined", ["Forward", "Scada"]), ("central", "combined", ["Forward", "Scada"]),
                ("auxiliary", "center", ["Scada"]), ("central", "node", ["Forward"])):
            with self.subTest(scenario=scenario, role=role):
                item = deployment(); item.update(scenario=scenario, role=role, components=components)
                item["services"] = {name: "powercomm-" + ("scada" if name == "Scada" else
                                    "forwarder" if role == "standalone" else "forwarder-managed") + ".service"
                                    for name in components}
                item["configRefs"] = {}
                if "Forward" in components:
                    item["configRefs"]["forward"] = "/tmp/powercomm/config/forward/runtime.json"
                if "Scada" in components:
                    item["configRefs"].update(scada="/tmp/powercomm/config/scada/server.json",
                                             scadaSecrets="/tmp/powercomm/config/scada/secrets.env")
                self.assert_contract("deployment.schema.json", item)

    def test_invalid_scenario_role_or_component_is_rejected(self):
        for scenario, role, components in (("forward", "combined", ["Forward", "Scada"]),
                ("auxiliary", "standalone", ["Forward"]), ("central", "center", ["Forward"]),
                ("forward", "node", ["Forward"])):
            with self.subTest(scenario=scenario, role=role):
                item = deployment(); item.update(scenario=scenario, role=role, components=components)
                self.assert_contract("deployment.schema.json", item, False)

    def test_installation_record_rejects_secret_values_unknown_fields_and_relative_refs(self):
        for field, value in (("password", "secret"), ("forward", "relative/config.json")):
            item = deployment(); item["configRefs"][field] = value
            self.assert_contract("deployment.schema.json", item, False)
        item = deployment(); item["installedAt"] = "not-a-time"
        self.assert_contract("deployment.schema.json", item, False)

    def test_plan_has_no_start_database_or_upgrade_side_effect(self):
        value = {"schemaVersion": 1, "scenario": "forward", "role": "standalone", "components": ["Forward"],
                 "mode": "user", "directories": {"prefix": "/tmp/i", "config": "/tmp/c", "data": "/tmp/d"},
                 "operations": ["verify-package", "install-selected-components", "create-private-configuration",
                                "create-private-state-directories"],
                 "requirements": {"Forward": ["qt-tls-openssl3", "sqlite-driver", "private-state-directory", "private-management-token"]},
                 "serviceActions": [{"component": "Forward", "service": "powercomm-forwarder.service",
                                     "action": "install-reference", "startsService": False}],
                 "startsServices": False, "modifiesDatabase": False, "upgradeSupported": False}
        self.assert_contract("plan.schema.json", value)
        for field in ("startsServices", "modifiesDatabase", "upgradeSupported"):
            item = deepcopy(value); item[field] = True
            self.assert_contract("plan.schema.json", item, False)

    def test_manifest_source_provenance_and_exclusive_component_ownership(self):
        for field, value in (("revision", "invalid"), ("dirty", 1), ("workingDiffSha256", "bad")):
            item = manifest(); item["sources"]["product"][field] = value
            self.assert_contract("manifest.schema.json", item, False)
        for name in ("bin/powercommscada-server", "bin/powercomm-forwarderd",
                     "lib/libQt6HttpServer.so.6", "lib/libmysqlclient.so.21", "lib/libmariadb.so.3"):
            item = manifest()
            item["files"][name] = {"sha256": "a" * 64, "size": 1, "executable": False,
                                    "components": ["Forward", "Scada"]}
            self.assert_contract("manifest.schema.json", item, False)

    def test_installation_service_names_follow_component_and_role(self):
        item = deployment(); item["services"]["Forward"] = "powercomm-scada.service"
        self.assert_contract("deployment.schema.json", item, False)
        item = deployment(); item.update(scenario="central", role="node")
        self.assert_contract("deployment.schema.json", item, False)
        item["services"]["Forward"] = "powercomm-forwarder-managed.service"
        self.assert_contract("deployment.schema.json", item)

    def test_plan_package_summary_and_service_actions(self):
        import sys
        sys.path.insert(0, str(ROOT / "packaging/product"))
        import deploy
        for scenario, role in (("forward", "combined"), ("auxiliary", "combined"),
                               ("auxiliary", "center"), ("auxiliary", "node"),
                               ("central", "combined"), ("central", "center"), ("central", "node")):
            for mode in ("user", "systemd"):
                item = deploy.scenario_plan(scenario, role, mode=mode)
                self.assert_contract("plan-v2.schema.json", item)
                item["package"] = {"packageId": "fixture", "sourceManifestSha256": "f" * 64,
                                   "selectedFileCount": 2, "selectedBytes": 1024,
                                   "bundledLibraries": ["libQt6Core.so.6"]}
                self.assert_contract("plan-v2.schema.json", item)
                bad = deepcopy(item); bad["serviceActions"][0]["startsService"] = True
                self.assert_contract("plan-v2.schema.json", bad, False)
                bad = deepcopy(item); bad["requirements"][item["components"][0]] = []
                self.assert_contract("plan-v2.schema.json", bad, False)
                bad = deepcopy(item); bad["package"]["selectedFileCount"] = True
                self.assert_contract("plan-v2.schema.json", bad, False)

    def test_standalone_runtime_configuration_has_only_secret_path(self):
        value = {"schemaVersion": 1, "mode": "standalone", "managementAddress": "127.0.0.1",
                 "managementPort": 8080, "managementTokenFile": "/tmp/data/management.token"}
        self.assert_contract("forward-runtime.schema.json", value)
        value["managementToken"] = "secret-value"
        self.assert_contract("forward-runtime.schema.json", value, False)

    def test_managed_first_activation_is_an_explicit_configuration_choice(self):
        value = {"schemaVersion": 1, "mode": "managed", "nodeId": "node-1", "authorityId": "scada-main",
                 "machineId": "machine-1", "allowFirstActivation": False,
                 "scada": {"host": "127.0.0.1", "port": 9443, "peerName": "scada.example.internal",
                           "caFile": "/tmp/c/ca.pem", "certificateFile": "/tmp/c/client.pem",
                           "privateKeyFile": "/tmp/c/client.key"}}
        self.assert_contract("forward-runtime.schema.json", value)
        value["allowFirstActivation"] = True
        self.assert_contract("forward-runtime.schema.json", value)
        value["scada"]["privateKey"] = "secret-key-body"
        self.assert_contract("forward-runtime.schema.json", value, False)

    def test_private_runtime_state_contains_process_identity(self):
        self.assert_contract("runtime-state.schema.json", {"schemaVersion": 1, "processes": {}})
        value = {"schemaVersion": 1, "processes": {"Forward": {"pid": 123, "startTicks": "456",
                                                               "packageId": "test", "ready": True}}}
        self.assert_contract("runtime-state.schema.json", value)
        value["processes"]["Forward"]["token"] = "secret"
        self.assert_contract("runtime-state.schema.json", value, False)


if __name__ == "__main__":
    unittest.main()
