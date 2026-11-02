#!/usr/bin/env python3
"""Independent, offline checks for the output-only recovery-plan contract.

--report additionally checks one bounded native report's canonical digest and
time ordering. Neither schema validity nor this checker creates a restore permit.
It never prints identities, references, report contents or credential data.
"""
import argparse
from copy import deepcopy
from datetime import datetime, timezone
import hashlib
import json
from pathlib import Path
import re
import sys
import unittest

from jsonschema import Draft202012Validator, FormatChecker

ROOT = Path(__file__).resolve().parents[2]
SCHEMA_PATH = ROOT / "contracts/package/v2/recovery-plan.schema.json"
MAXIMUM_REPORT_BYTES = 64 * 1024 * 1024
SCHEMA = json.loads(SCHEMA_PATH.read_text(encoding="utf-8"))
FORMATS = FormatChecker()


@FORMATS.checks("date-time", raises=(ValueError, OverflowError))
def utc_milliseconds(value):
    if not isinstance(value, str):
        return True
    if not re.fullmatch(r"[0-9]{4}-[0-9]{2}-[0-9]{2}T[0-9]{2}:[0-9]{2}:[0-9]{2}\.[0-9]{3}Z", value):
        return False
    datetime.strptime(value, "%Y-%m-%dT%H:%M:%S.%fZ")
    return True


VALIDATOR = Draft202012Validator(SCHEMA, format_checker=FORMATS)


def canonical_digest(report):
    content = {key: value for key, value in report.items() if key != "planSha256"}
    encoded = json.dumps(content, ensure_ascii=False, sort_keys=True, separators=(",", ":")).encode("utf-8")
    return hashlib.sha256(encoded).hexdigest()


def example():
    digest = hashlib.sha256(b"nonsecret planning metadata").hexdigest()
    report = {
        "schemaVersion": 1, "policyVersion": 1, "planId": "plan-1", "jobId": "job-1", "jobRowVersion": "3",
        "actor": {"subjectId": "human-1", "sessionId": "session-1", "authzVersion": "17"}, "grantId": "grant-1",
        "source": {"artifactId": "opaque-artifact-1", "packageId": "package-1", "deploymentId": "source-deployment",
            "identityDomainId": "source-domain", "schemaVersion": 32,
            "encryptedSha256": digest, "manifestSha256": digest, "validationReportSha256": digest,
            "stagingReportSha256": digest, "catalogSha256": digest},
        "target": {"instanceId": "target-instance", "deploymentId": "target-deployment", "identityDomainId": "target-domain",
            "schemaVersion": 32, "inventorySha256": digest, "configurationSha256": digest,
            "identitySha256": digest, "authzVectorSha256": digest},
        "dependencies": {"providerRevision": "provider-generation-1", "sourceTrusted": False,
            "maintenanceWindowVerified": False, "identityReviewVerified": False, "trustRebindingVerified": False,
            "secrets": [{"reference": "identity.password.pepper.v1", "status": "unknown", "versionId": ""}],
            "evidenceSha256": digest},
        "decisions": [{"key": {"kind": "project", "projectId": "project-1", "revisionId": "", "localId": "project-1", "containerId": ""},
            "participantId": "project.metadata", "classification": "new_entity", "action": "stage_pending_activation",
            "sourceSha256": digest, "targetSha256": "", "hasTargetRowVersion": False, "targetRowVersion": "0", "reasonCode": "NEW_ENTITY"}],
        "blockers": ["SOURCE_TRUST_UNRESOLVED", "RECOVERY_SQL_COMMIT_UNIMPLEMENTED"],
        "createdAt": "2026-10-13T02:00:00.000Z", "expiresAt": "2026-10-13T02:02:00.000Z",
        "planSha256": digest, "executionEligible": False, "activationEligible": False,
    }
    report["planSha256"] = canonical_digest(report)
    return report


def object_nodes(report):
    return [report, report["actor"], report["source"], report["target"], report["dependencies"],
        report["dependencies"]["secrets"][0], report["decisions"][0], report["decisions"][0]["key"]]


def strict_pairs(pairs):
    result = {}
    for key, value in pairs:
        if key in result:
            raise ValueError("RECOVERY_REPORT_DUPLICATE_FIELD")
        result[key] = value
    return result


def check_report(report):
    if not VALIDATOR.is_valid(report):
        raise ValueError("RECOVERY_REPORT_SCHEMA_INVALID")
    if report["planSha256"] != canonical_digest(report):
        raise ValueError("RECOVERY_REPORT_DIGEST_INVALID")
    created = datetime.strptime(report["createdAt"], "%Y-%m-%dT%H:%M:%S.%fZ").replace(tzinfo=timezone.utc)
    expires = datetime.strptime(report["expiresAt"], "%Y-%m-%dT%H:%M:%S.%fZ").replace(tzinfo=timezone.utc)
    if created >= expires:
        raise ValueError("RECOVERY_REPORT_TIME_ORDER_INVALID")
    if (expires - created).total_seconds() > 120:
        raise ValueError("RECOVERY_REPORT_TIME_LIMIT_INVALID")
    decision_keys = set()
    for decision in report["decisions"]:
        key = decision["key"]
        identity = tuple(key[name] for name in ("kind", "projectId", "revisionId", "localId", "containerId"))
        if identity in decision_keys:
            raise ValueError("RECOVERY_REPORT_DECISION_KEY_DUPLICATE")
        decision_keys.add(identity)
    references = [item["reference"] for item in report["dependencies"]["secrets"]]
    if len(set(references)) != len(references):
        raise ValueError("RECOVERY_REPORT_SECRET_REFERENCE_DUPLICATE")


class RecoveryPlanContractTest(unittest.TestCase):
    def reject(self, report):
        self.assertFalse(VALIDATOR.is_valid(report))

    def test_schema_is_valid_and_example_is_a_non_executable_report(self):
        Draft202012Validator.check_schema(SCHEMA)
        check_report(example())
        self.assertIs(example()["executionEligible"], False)
        self.assertIs(example()["activationEligible"], False)

    def test_every_object_layer_rejects_client_fields_and_credentials(self):
        for index in range(8):
            for key in ("approved", "password", "rawToken", "keyBytes", "path", "sql", "permissions"):
                report = example(); object_nodes(report)[index][key] = "untrusted"
                with self.subTest(layer=index, key=key): self.reject(report)

    def test_required_fields_cannot_be_omitted_at_any_layer(self):
        for index in range(8):
            for field in tuple(object_nodes(example())[index]):
                report = example(); del object_nodes(report)[index][field]
                with self.subTest(layer=index, field=field): self.reject(report)

    def test_schema_and_policy_versions_are_frozen(self):
        for field in ("schemaVersion", "policyVersion"):
            for value in (0, 2, "1", True):
                report = example(); report[field] = value; self.reject(report)

    def test_source_30_to_46_and_target_31_to_46_remain_non_executable(self):
        for node, versions in (("source", range(30, 47)), ("target", range(31, 47))):
            for value in versions:
                with self.subTest(supported=node, version=value):
                    report = example(); report[node]["schemaVersion"] = value
                    report["planSha256"] = canonical_digest(report)
                    check_report(report)
                    self.assertIs(report["executionEligible"], False)
                    self.assertIs(report["activationEligible"], False)
        for node, versions in (("source", (0, 29, 47, 100, "32", "unknown", True, None)),
                               ("target", (0, 29, 30, 47, 100, "32", "unknown", True, None))):
            for value in versions:
                with self.subTest(rejected=node, version=value):
                    report = example(); report[node]["schemaVersion"] = value; self.reject(report)

    def test_identifiers_are_bounded_ascii_and_paths_are_not_ids(self):
        for path in (("planId",), ("jobId",), ("grantId",), ("actor", "subjectId"), ("actor", "sessionId"),
                ("source", "artifactId"), ("target", "instanceId")):
            for value in ("", "a" * 65, "/tmp/report", "../other", "a/b", "id\n", "id\r\n", "id\0", "用户"):
                report = example(); node = report
                for part in path[:-1]: node = node[part]
                node[path[-1]] = value; self.reject(report)
        report = example(); report["planId"] = "a" * 64; self.assertTrue(VALIDATOR.is_valid(report))
        for node in ("source", "target"):
            for field in ("deploymentId", "identityDomainId"):
                report = example(); report[node][field] = "a" * 128; self.assertTrue(VALIDATOR.is_valid(report))
                report[node][field] += "a"; self.reject(report)
        report = example(); report["source"]["packageId"] = "a" * 129; self.reject(report)

    def test_entity_key_context_is_explicit_and_local_id_is_required(self):
        report = example(); key = report["decisions"][0]["key"]
        key.update(kind="archive_dataset", projectId="", revisionId="", localId="archive", containerId="project.packageJobs")
        self.assertTrue(VALIDATOR.is_valid(report))
        for field in ("projectId", "revisionId", "localId", "containerId"):
            report = example(); report["decisions"][0]["key"][field] = "a" * 65; self.reject(report)
        report = example(); report["decisions"][0]["key"]["localId"] = ""; self.reject(report)
        report = example(); report["decisions"][0]["key"]["kind"] = "a" * 49; self.reject(report)

    def test_versions_are_canonical_uint64_strings(self):
        for field in ("jobRowVersion", "authzVersion", "targetRowVersion"):
            for value in ("", "0", "01", "+1", "-1", "1 ", "1\n", "18446744073709551616", 1, True, None):
                report = example()
                if field == "authzVersion": report["actor"][field] = value
                elif field == "targetRowVersion":
                    report["decisions"][0].update(hasTargetRowVersion=True, targetSha256=report["source"]["catalogSha256"], targetRowVersion=value)
                else: report[field] = value
                self.reject(report)
            report = example()
            if field == "authzVersion": report["actor"][field] = str(2**64 - 1)
            elif field == "targetRowVersion": report["decisions"][0].update(hasTargetRowVersion=True, targetSha256=report["source"]["catalogSha256"], targetRowVersion=str(2**64 - 1))
            else: report[field] = str(2**64 - 1)
            self.assertTrue(VALIDATOR.is_valid(report))

    def test_target_version_flag_and_digest_cannot_contradict(self):
        report = example(); report["decisions"][0]["targetRowVersion"] = "1"; self.reject(report)
        report = example(); report["decisions"][0]["hasTargetRowVersion"] = True; self.reject(report)
        report["decisions"][0]["targetRowVersion"] = "1"; self.reject(report)
        report["decisions"][0]["targetSha256"] = report["target"]["inventorySha256"]
        self.assertTrue(VALIDATOR.is_valid(report))

    def test_digests_are_exact_lowercase_hex(self):
        for value in ("", "a" * 63, "a" * 65, "A" * 64, "g" * 64, "0" * 64 + "\n", "界" * 64, None, 1):
            report = example(); report["source"]["catalogSha256"] = value; self.reject(report)
            report = example(); report["planSha256"] = value; self.reject(report)
        report = example(); report["decisions"][0]["sourceSha256"] = ""; self.reject(report)

    def test_secret_status_and_opaque_versions_are_closed(self):
        for status in SCHEMA["$defs"]["secretEvidence"]["properties"]["status"]["enum"]:
            report = example(); secret = report["dependencies"]["secrets"][0]; secret["status"] = status
            if status == "verified_compatible": secret["versionId"] = "provider-version-2"
            self.assertTrue(VALIDATOR.is_valid(report))
        report = example(); report["dependencies"]["secrets"][0]["status"] = "verified_compatible"; self.reject(report)
        for field in ("providerRevision", "versionId"):
            for value in ("a" * 129, "opaque version", "../key", "version\n"):
                report = example()
                if field == "providerRevision": report["dependencies"][field] = value
                else: report["dependencies"]["secrets"][0][field] = value
                self.reject(report)
        report = example(); report["dependencies"]["providerRevision"] = ""; self.reject(report)
        report = example(); report["dependencies"]["secrets"][0]["reference"] = "a" * 256; self.assertTrue(VALIDATOR.is_valid(report))
        report["dependencies"]["secrets"][0]["reference"] += "a"; self.reject(report)
        report = example(); report["dependencies"]["secrets"][0]["status"] = "available"; self.reject(report)

    def test_decision_enums_and_reason_codes_are_closed(self):
        for field in ("classification", "action"):
            report = example(); report["decisions"][0][field] = "restore_now"; self.reject(report)
        for value in ("", "approved", "中文错误", "BAD_CODE\n", "A" * 65, "reason/secret"):
            report = example(); report["decisions"][0]["reasonCode"] = value; self.reject(report)
        report = example(); report["blockers"] *= 2; self.reject(report)

    def test_classification_and_action_pairs_are_conservative(self):
        allowed = {
            "new_entity": {"stage_pending_activation", "review_identity", "disable_and_review_trust"},
            "identical_entity": {"keep_existing"}, "content_conflict": {"block"},
            "identity_kind_conflict": {"block"}, "login_name_conflict": {"block"},
            "archive_only": {"archive_in_source_namespace"}, "runtime_quarantine": {"quarantine_runtime"},
            "derived_rebuild": {"rebuild_artifact"},
        }
        for classification, actions in allowed.items():
            for action in SCHEMA["$defs"]["decision"]["properties"]["action"]["enum"]:
                report = example(); report["decisions"][0].update(classification=classification, action=action)
                with self.subTest(classification=classification, action=action):
                    self.assertEqual(VALIDATOR.is_valid(report), action in actions)

    def test_unimplemented_commit_blocker_cannot_be_removed(self):
        for blockers in ([], ["SOURCE_TRUST_UNRESOLVED"]):
            report = example(); report["blockers"] = blockers; self.reject(report)

    def test_collection_limits_reject_without_silently_truncating(self):
        report = example(); report["decisions"] = report["decisions"] * 100001; self.reject(report)
        report = example(); report["dependencies"]["secrets"] *= 10001; self.reject(report)
        report = example(); report["blockers"] = [f"REASON_{index}" for index in range(129)]; self.reject(report)

    def test_time_values_are_valid_utc_milliseconds(self):
        for value in ("2026-02-29T00:00:00.000Z", "2026-10-13T02:00:00Z", "2026-10-13T02:00:00.000+00:00", "2026-10-13T24:00:00.000Z", "2026-10-13T02:00:00.000Z\n"):
            report = example(); report["createdAt"] = value; self.reject(report)
        report = example(); report["createdAt"] = "2028-02-29T00:00:00.000Z"; self.assertTrue(VALIDATOR.is_valid(report))

    def test_dependency_claims_never_enable_execution_or_activation(self):
        report = example()
        report["dependencies"].update(sourceTrusted=True, maintenanceWindowVerified=True, identityReviewVerified=True, trustRebindingVerified=True)
        report["dependencies"]["secrets"][0].update(status="verified_compatible", versionId="controlled-version-1")
        report["blockers"] = ["RECOVERY_SQL_COMMIT_UNIMPLEMENTED"]; report["planSha256"] = canonical_digest(report)
        check_report(report)
        for field in ("executionEligible", "activationEligible"):
            for value in (True, 0, 1, "false", None):
                invalid = deepcopy(report); invalid[field] = value; self.reject(invalid)

    def test_report_digest_binds_source_target_dependencies_and_owner(self):
        for field in ("actor", "source", "target", "dependencies"):
            report = example(); node = report[field]
            changed = "subjectId" if field == "actor" else "catalogSha256" if field == "source" else "inventorySha256" if field == "target" else "providerRevision"
            node[changed] = "changed-subject" if field == "actor" else "provider-generation-2" if field == "dependencies" else "b" * 64
            self.assertTrue(VALIDATOR.is_valid(report))
            with self.assertRaisesRegex(ValueError, "RECOVERY_REPORT_DIGEST_INVALID"): check_report(report)
        # Rehashing a structurally valid document is still no authenticated permit.
        report["planSha256"] = canonical_digest(report); check_report(report)
        self.assertIs(report["executionEligible"], False)

    def test_semantic_time_and_duplicate_keys_are_separate_from_schema(self):
        report = example(); report["expiresAt"] = report["createdAt"]; report["planSha256"] = canonical_digest(report)
        with self.assertRaisesRegex(ValueError, "TIME_ORDER"): check_report(report)
        report = example(); report["expiresAt"] = "2026-10-13T02:02:00.001Z"; report["planSha256"] = canonical_digest(report)
        with self.assertRaisesRegex(ValueError, "TIME_LIMIT"): check_report(report)
        report = example(); report["decisions"].append(deepcopy(report["decisions"][0])); report["planSha256"] = canonical_digest(report)
        with self.assertRaisesRegex(ValueError, "DECISION_KEY_DUPLICATE"): check_report(report)
        report = example(); report["dependencies"]["secrets"].append(deepcopy(report["dependencies"]["secrets"][0])); report["planSha256"] = canonical_digest(report)
        with self.assertRaisesRegex(ValueError, "SECRET_REFERENCE_DUPLICATE"): check_report(report)
        with self.assertRaisesRegex(ValueError, "DUPLICATE_FIELD"): json.loads('{"schemaVersion":1,"schemaVersion":1}', object_pairs_hook=strict_pairs)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--report", type=Path)
    args, unittest_args = parser.parse_known_args()
    if args.report:
        try:
            if args.report.stat().st_size > MAXIMUM_REPORT_BYTES:
                raise ValueError("RECOVERY_REPORT_SIZE_LIMIT")
            with args.report.open("rb") as stream:
                raw = stream.read(MAXIMUM_REPORT_BYTES + 1)
            if len(raw) > MAXIMUM_REPORT_BYTES:
                raise ValueError("RECOVERY_REPORT_SIZE_LIMIT")
            report = json.loads(raw, object_pairs_hook=strict_pairs)
            check_report(report)
        except (ValueError, OSError, RecursionError):
            print("Recovery plan report rejected", file=sys.stderr); return 2
        print("Recovery plan report conforms and remains non-executable"); return 0
    result = unittest.main(argv=[sys.argv[0], *unittest_args], exit=False)
    return 0 if result.result.wasSuccessful() else 1


if __name__ == "__main__":
    raise SystemExit(main())
