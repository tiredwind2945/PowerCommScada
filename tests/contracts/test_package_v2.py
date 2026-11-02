#!/usr/bin/env python3
"""Independent JSON Schema boundaries and authenticated C++ capture evidence.

Default mode is suitable for CTest. --capture authenticates a bounded test
artifact in memory, then validates its emitted manifest and event stream records.
It never writes plaintext or reports identifiers, secret references or payloads.
"""

import argparse
from collections import Counter
from copy import deepcopy
from datetime import date
import hashlib
import json
import os
from pathlib import Path
import random
import re
import struct
import sys
import unittest

from jsonschema import Draft202012Validator, FormatChecker, RefResolver


ROOT = Path(__file__).resolve().parents[2]
MANIFEST_PATH = ROOT / "contracts/package/v2/manifest.schema.json"
STREAM_PATH = ROOT / "contracts/package/v1/event-input-stream-checkpoint.schema.json"
JOB_ARCHIVE_PATH = ROOT / "contracts/package/v2/package-job-archive.schema.json"
INSTANCE_GRANT_PATH = ROOT / "contracts/package/operations/v1/instance-grants.schema.json"
UINT64_MAX = 2**64 - 1
EMPTY_SHA256 = hashlib.sha256(b"").hexdigest()
# This in-memory evidence verifier can hold one maximum typed PDF record plus
# metadata. It remains below the product's streaming 10 GiB aggregate budget.
CAPTURE_EVIDENCE_LIMIT = 256 * 1024 * 1024
RECORD_LIMIT = 192 * 1024 * 1024
MANIFEST_LIMIT = 1024 * 1024
FORMATS = FormatChecker()


if "date-time" not in FORMATS.checkers:
    @FORMATS.checks("date-time", raises=ValueError)
    def rfc3339_datetime(value):
        # jsonschema's RFC3339 extra is absent on the test host. Keep format
        # assertion local and offline instead of silently accepting any string.
        if not isinstance(value, str):
            return True
        match = re.fullmatch(
            r"([0-9]{4})-([0-9]{2})-([0-9]{2})[Tt]([0-9]{2}):([0-9]{2}):"
            r"([0-9]{2})(?:\.[0-9]+)?(?:[Zz]|[+-]([0-9]{2}):([0-9]{2}))", value
        )
        if not match:
            return False
        year, month, day, hour, minute, second = map(int, match.groups()[:6])
        date(year, month, day)
        return (hour <= 23 and minute <= 59 and second <= 60
                and (match[7] is None or (int(match[7]) <= 23 and int(match[8]) <= 59)))


class LocalOnlyResolver(RefResolver):
    def resolve_remote(self, uri):
        # The installed jsonschema 4.10 runtime uses RefResolver. These schemas
        # need local fragments only; forbid every network/file fallback.
        raise RuntimeError("PACKAGE_SCHEMA_EXTERNAL_REFERENCE_FORBIDDEN")


def load_validator(path):
    schema = json.loads(path.read_text(encoding="utf-8"))
    Draft202012Validator.check_schema(schema)
    return schema, Draft202012Validator(
        schema, resolver=LocalOnlyResolver.from_schema(schema), format_checker=FORMATS
    )


MANIFEST_SCHEMA, MANIFEST_VALIDATOR = load_validator(MANIFEST_PATH)
STREAM_SCHEMA, STREAM_VALIDATOR = load_validator(STREAM_PATH)
JOB_ARCHIVE_SCHEMA, JOB_ARCHIVE_VALIDATOR = load_validator(JOB_ARCHIVE_PATH)
INSTANCE_GRANT_SCHEMA, INSTANCE_GRANT_VALIDATOR = load_validator(INSTANCE_GRANT_PATH)


def manifest_fixture(scope="instance"):
    """Wire-shape fixture; source/graph completeness is checked by C++ separately."""
    result = {
        "packageId": "backup-1",
        "packageType": "full_backup",
        "formatVersion": 2,
        "producerVersion": "contract-test",
        "sourceDeploymentId": "deployment-1",
        "sourceIdentityDomainId": "identity-1",
        "projectId": "",
        "projectRevisionId": "",
        "authzVersion": "",
        "exportBoundary": "2026-10-13T01:02:03.004Z",
        "security": {
            "encrypted": True,
            "algorithm": "AES-256-GCM",
            "keyReference": "env:test_key",
        },
        "modules": [
            {"participantId": "event.inputStreamCheckpoints", "schemaVersion": 1, "required": True}
        ],
        "entries": [{
            "path": "records/event.inputStreamCheckpoints.ndjson",
            "participantId": "event.inputStreamCheckpoints",
            "recordCount": "0",
            "uncompressedBytes": "0",
            "sha256": EMPTY_SHA256,
        }],
        "unmetDependencies": [],
        "scope": scope,
        "projects": [{
            "projectId": "project-1",
            "activeRevisionId": "revision-1",
            "projectRowVersion": "1",
            "revisions": [{
                "revisionId": "revision-1", "rowVersion": "1", "contentSha256": EMPTY_SHA256,
            }],
            "configurationSha256": EMPTY_SHA256,
        }],
        "identitySnapshot": {
            "accountCount": "0", "roleCount": "0", "bindingCount": "0",
            "contentSha256": EMPTY_SHA256, "authzVectorSha256": EMPTY_SHA256,
        },
        "watermarks": [{
            "participantId": "event.inputStreamCheckpoints",
            "projectId": "", "nodeId": "", "streamId": "",
            "nextSequence": "0", "recordCount": "0", "contentSha256": EMPTY_SHA256,
        }],
        "externalSecretRefs": [],
        "sourceSchemaVersion": 32,
    }
    if scope == "project":
        result.update(projectId="project-1", projectRevisionId="revision-1", authzVersion="1")
        result["packageType"] = "full_project"
    return result


def stream_fixture():
    return {
        "recordType": "eventInputStreamCheckpoint", "schemaVersion": 1,
        "projectId": "project-1", "nodeId": "node-1", "streamId": "stream-1",
        "nextSequence": "9007199254740993", "checkpointId": "checkpoint-1",
    }


def set_path(document, path, value):
    target = document
    for component in path[:-1]:
        target = target[component]
    target[path[-1]] = value


UINT64_PATHS = [
    ("entries", 0, "recordCount"), ("entries", 0, "uncompressedBytes"),
    ("projects", 0, "projectRowVersion"), ("projects", 0, "revisions", 0, "rowVersion"),
    ("identitySnapshot", "accountCount"), ("identitySnapshot", "roleCount"),
    ("identitySnapshot", "bindingCount"), ("watermarks", 0, "nextSequence"),
    ("watermarks", 0, "recordCount"),
]


class PackageV2SchemaTests(unittest.TestCase):
    def test_deployment_instance_grant_shape_and_disabled_example(self):
        Draft202012Validator.check_schema(INSTANCE_GRANT_SCHEMA)
        example = json.loads((ROOT / "config/instance-grants.example.json").read_text(encoding="utf-8"))
        self.assertTrue(INSTANCE_GRANT_VALIDATOR.is_valid(example))
        self.assertTrue(example["grants"])
        self.assertTrue(all(not grant["enabled"] for grant in example["grants"]))
        for value in ("1", str(2**53 + 1), str(UINT64_MAX)):
            changed = deepcopy(example)
            changed["grants"][0]["authzVersion"] = value
            self.assertTrue(INSTANCE_GRANT_VALIDATOR.is_valid(changed))
        for field, invalid_values in {
            "authzVersion": ("0", "01", str(UINT64_MAX + 1), "1\n", 1, True),
            "permissions": (["backup.full.restore", "backup.full.restore"], ["project.publish"], ["*"]),
            "validUntil": ("2026-99-99T25:61:61.000Z", "2026-10-13T01:02:03Z", "2026-10-13T01:02:03.004Z\n"),
            "subjectId": ("human\n", "human/1", "a" * 65),
            "enabled": ("true", 1),
        }.items():
            for invalid in invalid_values:
                with self.subTest(field=field, invalid=invalid):
                    changed = deepcopy(example)
                    changed["grants"][0][field] = invalid
                    self.assertFalse(INSTANCE_GRANT_VALIDATOR.is_valid(changed))
        for field in ("approved", "sessionToken", "artifactPath"):
            changed = deepcopy(example)
            changed["grants"][0][field] = "untrusted"
            self.assertFalse(INSTANCE_GRANT_VALIDATOR.is_valid(changed))

    def test_nonblank_metadata_and_codec_module_version_bound(self):
        for path in (("producerVersion",), ("security", "keyReference")):
            for value in (" ", "\t\n", "\u00a0"):
                example = manifest_fixture()
                set_path(example, path, value)
                self.assertFalse(MANIFEST_VALIDATOR.is_valid(example))
        example = manifest_fixture("project")
        example["authzVersion"] = " "
        self.assertFalse(MANIFEST_VALIDATOR.is_valid(example))
        example = manifest_fixture()
        example["modules"][0]["schemaVersion"] = 2**31
        self.assertFalse(MANIFEST_VALIDATOR.is_valid(example))

    def test_schemas_are_valid_draft_2020_12(self):
        self.assertEqual(MANIFEST_SCHEMA["$schema"], "https://json-schema.org/draft/2020-12/schema")
        self.assertEqual(STREAM_SCHEMA["$schema"], "https://json-schema.org/draft/2020-12/schema")
        Draft202012Validator.check_schema(MANIFEST_SCHEMA)
        Draft202012Validator.check_schema(STREAM_SCHEMA)

    def test_wire_examples_and_empty_instance(self):
        self.assertTrue(MANIFEST_VALIDATOR.is_valid(manifest_fixture()))
        self.assertTrue(MANIFEST_VALIDATOR.is_valid(manifest_fixture("project")))
        self.assertTrue(STREAM_VALIDATOR.is_valid(stream_fixture()))
        empty = manifest_fixture()
        empty["projects"] = []
        self.assertTrue(MANIFEST_VALIDATOR.is_valid(empty))

    def test_uint64_boundaries_are_lossless_strings_in_every_field(self):
        for path in UINT64_PATHS:
            for value in ("0", "1", str(2**53 + 1), str(UINT64_MAX)):
                with self.subTest(path=path, value=value):
                    example = manifest_fixture()
                    set_path(example, path, value)
                    self.assertTrue(MANIFEST_VALIDATOR.is_valid(example))
            for value in (str(UINT64_MAX + 1), "99999999999999999999", "1" * 21,
                          "01", "00", "+1", "-1", "1.0", "1e2", " 1", "1 ",
                          "1\n", "1\r\n", "1\u2028", "\u0661", "", 1, 1.0, True, None):
                with self.subTest(path=path, value=value):
                    example = manifest_fixture()
                    set_path(example, path, value)
                    self.assertFalse(MANIFEST_VALIDATOR.is_valid(example))

    def test_uint64_range_pattern_matches_arithmetic_at_digit_branches(self):
        # An arithmetic oracle, rather than another copy of the range regex,
        # catches holes between the long 20-digit alternatives.
        numbers = {0, 1, 2**53 - 1, 2**53, 2**53 + 1, UINT64_MAX - 1,
                   UINT64_MAX, UINT64_MAX + 1, 10**20 - 1}
        for exponent in range(1, 21):
            numbers.update((10**exponent - 1, 10**exponent, 10**exponent + 1))
        limit = str(UINT64_MAX)
        for offset, digit in enumerate(limit):
            for replacement in range(10):
                prefix = limit[:offset] + str(replacement)
                numbers.add(int(prefix + "0" * (19 - offset)))
                numbers.add(int(prefix + "9" * (19 - offset)))
        rng = random.Random(0x5037)
        numbers.update(rng.randrange(10**19, 10**20) for _ in range(400))
        unsigned_schema = {"$ref": "#/$defs/uint64String", "$defs": MANIFEST_SCHEMA["$defs"]}
        unsigned = Draft202012Validator(
            unsigned_schema, resolver=LocalOnlyResolver.from_schema(unsigned_schema)
        )
        for number in numbers:
            with self.subTest(number=number):
                self.assertEqual(unsigned.is_valid(str(number)), 0 <= number <= UINT64_MAX)
                example = stream_fixture()
                example["nextSequence"] = str(number)
                self.assertEqual(STREAM_VALIDATOR.is_valid(example), 1 <= number <= UINT64_MAX)

    def test_stream_sequence_requires_positive_canonical_uint64(self):
        for value in ("0", str(UINT64_MAX + 1), "01", "+1", "-1", "1e0", "1\n",
                      "1\r\n", "1\u2028", "\u0661", "", 1, 1.0, True, None):
            with self.subTest(value=value):
                example = stream_fixture()
                example["nextSequence"] = value
                self.assertFalse(STREAM_VALIDATOR.is_valid(example))

    def test_manifest_stable_ids_and_digests_reject_trailing_line_endings(self):
        id_paths = [("packageId",), ("sourceDeploymentId",), ("sourceIdentityDomainId",),
                    ("modules", 0, "participantId"), ("entries", 0, "participantId"),
                    ("projects", 0, "projectId"), ("projects", 0, "activeRevisionId"),
                    ("projects", 0, "revisions", 0, "revisionId"),
                    ("watermarks", 0, "participantId"), ("watermarks", 0, "projectId"),
                    ("watermarks", 0, "nodeId"), ("watermarks", 0, "streamId")]
        digest_paths = [("entries", 0, "sha256"), ("projects", 0, "configurationSha256"),
                        ("projects", 0, "revisions", 0, "contentSha256"),
                        ("identitySnapshot", "contentSha256"), ("identitySnapshot", "authzVectorSha256"),
                        ("watermarks", 0, "contentSha256")]
        for path, valid in [(path, "a" * 128) for path in id_paths] + [
                (path, EMPTY_SHA256) for path in digest_paths]:
            example = manifest_fixture()
            set_path(example, path, valid)
            self.assertTrue(MANIFEST_VALIDATOR.is_valid(example))
            for suffix in ("\n", "\r\n", "\u2028", "x"):
                with self.subTest(path=path, suffix=suffix):
                    example = manifest_fixture()
                    set_path(example, path, valid + suffix)
                    self.assertFalse(MANIFEST_VALIDATOR.is_valid(example))

    def test_stream_ids_have_exact_ascii_and_length_boundaries(self):
        for field in ("projectId", "nodeId", "streamId", "checkpointId"):
            for value in ("a", "a" * 64, "A0._:-"):
                example = stream_fixture()
                example[field] = value
                self.assertTrue(STREAM_VALIDATOR.is_valid(example))
            for value in ("", "a" * 65, "a\n", "a\r\n", "a\u2028", "a/b", "a b", "_a", "\u00e9"):
                with self.subTest(field=field, value=value):
                    example = stream_fixture()
                    example[field] = value
                    self.assertFalse(STREAM_VALIDATOR.is_valid(example))

    def test_unknown_fields_are_rejected_at_every_object_layer(self):
        object_paths = [(), ("security",), ("modules", 0), ("entries", 0),
                        ("projects", 0), ("projects", 0, "revisions", 0),
                        ("identitySnapshot",), ("watermarks", 0)]
        for path in object_paths:
            with self.subTest(path=path):
                example = manifest_fixture()
                target = example
                for component in path:
                    target = target[component]
                target["unexpectedField"] = "untrusted"
                self.assertFalse(MANIFEST_VALIDATOR.is_valid(example))
        for field in ("sourceGeneration", "configRevision", "trustedRealtime", "sessionId"):
            example = stream_fixture()
            example[field] = "untrusted"
            self.assertFalse(STREAM_VALIDATOR.is_valid(example))

    def test_retained_stream_v2_requires_explicit_proven_baseline_position(self):
        example = stream_fixture()
        example.update(schemaVersion=2, retainedFrom="2", nextSequence="4")
        self.assertTrue(STREAM_VALIDATOR.is_valid(example))
        for value in ("0", "1", "01", str(UINT64_MAX + 1), 2, None):
            changed = deepcopy(example)
            changed["retainedFrom"] = value
            self.assertFalse(STREAM_VALIDATOR.is_valid(changed))
        for version in (1, 3, "2"):
            changed = deepcopy(example)
            changed["schemaVersion"] = version
            self.assertFalse(STREAM_VALIDATOR.is_valid(changed))
        del example["retainedFrom"]
        self.assertFalse(STREAM_VALIDATOR.is_valid(example))

    def test_required_fields_cannot_be_omitted(self):
        for field in MANIFEST_SCHEMA["required"]:
            with self.subTest(schema="manifest", field=field):
                example = manifest_fixture()
                del example[field]
                self.assertFalse(MANIFEST_VALIDATOR.is_valid(example))
        for field in STREAM_SCHEMA["required"]:
            with self.subTest(schema="stream", field=field):
                example = stream_fixture()
                del example[field]
                self.assertFalse(STREAM_VALIDATOR.is_valid(example))

    def test_instance_is_format_two_full_backup_with_no_project_selector(self):
        for field, invalid_values in {
            "formatVersion": (1, 3, "2", True),
            "scope": ("global", "Instance", "", None),
            "packageType": ("full_project", "sanitized_template"),
            "projectId": ("project-1",), "projectRevisionId": ("revision-1",),
            "authzVersion": ("1",),
        }.items():
            for invalid in invalid_values:
                with self.subTest(field=field, invalid=invalid):
                    example = manifest_fixture()
                    example[field] = invalid
                    self.assertFalse(MANIFEST_VALIDATOR.is_valid(example))

    def test_project_requires_nonempty_valid_selectors(self):
        for field in ("projectId", "projectRevisionId", "authzVersion"):
            example = manifest_fixture("project")
            example[field] = ""
            self.assertFalse(MANIFEST_VALIDATOR.is_valid(example))
        for field in ("projectId", "projectRevisionId"):
            for invalid in ("a\n", "a/b", "a" * 129):
                example = manifest_fixture("project")
                example[field] = invalid
                self.assertFalse(MANIFEST_VALIDATOR.is_valid(example))

    def test_complete_packages_require_authenticated_encryption(self):
        for scope in ("instance", "project"):
            for field, invalid_values in {
                "encrypted": (False, "true", 1),
                "algorithm": ("", "AES-256-CBC", "AES-256-GCM\n"),
                "keyReference": ("", None),
            }.items():
                for invalid in invalid_values:
                    with self.subTest(scope=scope, field=field, invalid=invalid):
                        example = manifest_fixture(scope)
                        example["security"][field] = invalid
                        self.assertFalse(MANIFEST_VALIDATOR.is_valid(example))

    def test_external_secret_refs_are_bounded_unique_references(self):
        for value in ([], ["env:pepper-1", "vault:identity.pepper"], ["a" * 256]):
            example = manifest_fixture()
            example["externalSecretRefs"] = value
            self.assertTrue(MANIFEST_VALIDATOR.is_valid(example))
        for value in (["env:pepper", "env:pepper"], ["a" * 257], ["a\n"], ["a\r\n"],
                      ["a/b"], ["a b"], [""], [None], "env:pepper"):
            example = manifest_fixture()
            example["externalSecretRefs"] = value
            self.assertFalse(MANIFEST_VALIDATOR.is_valid(example))

    def test_source_schema_version_is_bounded_integer(self):
        for value in (1, 4294967295):
            example = manifest_fixture()
            example["sourceSchemaVersion"] = value
            self.assertTrue(MANIFEST_VALIDATOR.is_valid(example))
        for value in (0, -1, 4294967296, "32", 1.5, True, None):
            example = manifest_fixture()
            example["sourceSchemaVersion"] = value
            self.assertFalse(MANIFEST_VALIDATOR.is_valid(example))

    def test_timestamp_and_path_wire_constraints(self):
        for invalid in ("2026-10-13", "2026-99-99T25:61:61Z", "not-a-date"):
            example = manifest_fixture()
            example["exportBoundary"] = invalid
            self.assertFalse(MANIFEST_VALIDATOR.is_valid(example))
        for invalid in ("../record", "records/../record", "/record", "C:/record", "a\\record", "record\n"):
            example = manifest_fixture()
            example["entries"][0]["path"] = invalid
            self.assertFalse(MANIFEST_VALIDATOR.is_valid(example))

    def test_job_archive_excludes_owned_artifact_and_execution_metadata(self):
        record = {
            "recordType": "packageJobArchive", "schemaVersion": 2, "archived": True,
            "jobId": "job-1", "operationId": "operation-1", "actorId": "actor-1",
            "artifactSha256": EMPTY_SHA256, "sourceIdentityDomainId": "",
            "manifestSha256": "", "validationReportSha256": "", "stagingReportSha256": "",
            "rejectionCode": "", "originalState": "uploaded", "rowVersion": str(UINT64_MAX),
            "createdAt": "2026-10-13T01:02:03.004Z", "updatedAt": "2026-10-13T01:02:03.004Z",
        }
        self.assertTrue(JOB_ARCHIVE_VALIDATOR.is_valid(record))
        for field in ("artifactId", "key", "path", "executionAuthorized"):
            changed = deepcopy(record); changed[field] = "untrusted"
            self.assertFalse(JOB_ARCHIVE_VALIDATOR.is_valid(changed))
        for field, value in (("archived", False), ("rowVersion", "0"),
                             ("rowVersion", str(UINT64_MAX + 1)), ("rowVersion", "1\n"),
                             ("rowVersion", 1), ("jobId", "job-1\n"), ("schemaVersion", 3)):
            changed = deepcopy(record); changed[field] = value
            self.assertFalse(JOB_ARCHIVE_VALIDATOR.is_valid(changed))
        changed = deepcopy(record); changed["originalState"] = "staged"
        self.assertFalse(JOB_ARCHIVE_VALIDATOR.is_valid(changed))
        changed.update(sourceIdentityDomainId="source-domain", manifestSha256=EMPTY_SHA256,
                       validationReportSha256=EMPTY_SHA256, stagingReportSha256=EMPTY_SHA256)
        self.assertTrue(JOB_ARCHIVE_VALIDATOR.is_valid(changed))

    def test_job_archive_v2_isolation_states_do_not_expand_legacy_v1(self):
        record = {
            "recordType": "packageJobArchive", "schemaVersion": 2, "archived": True,
            "jobId": "job-1", "operationId": "operation-1", "actorId": "actor-1",
            "artifactSha256": EMPTY_SHA256, "sourceIdentityDomainId": "source-domain",
            "manifestSha256": EMPTY_SHA256, "validationReportSha256": EMPTY_SHA256,
            "stagingReportSha256": EMPTY_SHA256, "rejectionCode": "", "originalState": "isolating",
            "rowVersion": "4", "createdAt": "2026-10-13T01:02:03.004Z", "updatedAt": "2026-10-13T01:02:03.004Z",
        }
        for state in ("isolating", "isolated"):
            record["originalState"] = state
            self.assertTrue(JOB_ARCHIVE_VALIDATOR.is_valid(record))
            legacy = deepcopy(record); legacy["schemaVersion"] = 1
            self.assertFalse(JOB_ARCHIVE_VALIDATOR.is_valid(legacy))
            future = deepcopy(record); future["schemaVersion"] = 3
            self.assertFalse(JOB_ARCHIVE_VALIDATOR.is_valid(future))
            for field in ("sourceIdentityDomainId", "manifestSha256", "validationReportSha256", "stagingReportSha256"):
                missing = deepcopy(record); missing[field] = ""
                self.assertFalse(JOB_ARCHIVE_VALIDATOR.is_valid(missing))
        record.update(schemaVersion=1, originalState="staged")
        self.assertTrue(JOB_ARCHIVE_VALIDATOR.is_valid(record))
    def test_generation_diagnostics_only_expose_bounded_constant_codes(self):
        for error in (ValueError("ISOLATION_ARCHIVE_SCHEMA_INVALID"), ValueError("ISOLATION_SOURCE_PARTICIPANT_LIMIT")):
            self.assertEqual(str(generation_evidence_error(error)), "CAPTURE_GENERATION_ARCHIVE_INVALID:" + str(error))
        for error in (ValueError("sensitive arbitrary text"), ValueError("用户"), ValueError("ISOLATION_" + "A" * 64),
                ValueError("ISOLATION_PRIVATE_PATH=/tmp/input"), ValueError("ISOLATION_ERROR\nSECRET"), RecursionError("internal")):
            self.assertEqual(str(generation_evidence_error(error)), "CAPTURE_GENERATION_ARCHIVE_INVALID")


class CaptureEvidenceError(Exception):
    """Only a safe stage code is exposed to callers; never payload contents."""


def generation_evidence_error(error):
    reason = str(error)
    if isinstance(error, ValueError) and len(reason) <= 64 and re.fullmatch(r"ISOLATION_[A-Z0-9_]+", reason):
        return CaptureEvidenceError("CAPTURE_GENERATION_ARCHIVE_INVALID:" + reason)
    return CaptureEvidenceError("CAPTURE_GENERATION_ARCHIVE_INVALID")


def strict_object(payload):
    def unique_pairs(pairs):
        result = {}
        for key, value in pairs:
            if key in result:
                raise CaptureEvidenceError("CAPTURE_JSON_DUPLICATE_KEY")
            result[key] = value
        return result

    def reject_constant(_):
        raise CaptureEvidenceError("CAPTURE_JSON_NONFINITE")

    try:
        result = json.loads(payload, object_pairs_hook=unique_pairs, parse_constant=reject_constant)
    except (UnicodeError, ValueError, RecursionError) as error:
        raise CaptureEvidenceError("CAPTURE_JSON_INVALID") from error
    if not isinstance(result, dict):
        raise CaptureEvidenceError("CAPTURE_JSON_NOT_OBJECT")
    return result


def validate_capture(path, key_env):
    # The cap is specific to evidence runs, not the product's streaming limit.
    key_text = os.environ.get(key_env, "")
    if not re.fullmatch(r"[0-9a-fA-F]{64}", key_text):
        raise CaptureEvidenceError("CAPTURE_KEY_ENV_INVALID")
    try:
        with path.open("rb") as source:
            if os.fstat(source.fileno()).st_size > CAPTURE_EVIDENCE_LIMIT:
                raise CaptureEvidenceError("CAPTURE_EVIDENCE_SIZE_LIMIT")
            sealed = source.read(CAPTURE_EVIDENCE_LIMIT + 1)
    except OSError as error:
        raise CaptureEvidenceError("CAPTURE_EVIDENCE_READ_FAILED") from error
    if len(sealed) > CAPTURE_EVIDENCE_LIMIT or len(sealed) < 36 or sealed[:8] != b"PCSPKG2\n":
        raise CaptureEvidenceError("CAPTURE_HEADER_OR_SIZE_INVALID")
    try:
        from cryptography.exceptions import InvalidTag
        from cryptography.hazmat.primitives.ciphers.aead import AESGCM
    except ImportError as error:
        raise CaptureEvidenceError("CAPTURE_CRYPTOGRAPHY_UNAVAILABLE") from error
    try:
        # AESGCM returns plaintext only after validating the complete tag/AAD.
        plain = AESGCM(bytes.fromhex(key_text)).decrypt(sealed[8:20], sealed[20:], sealed[:20])
    except InvalidTag as error:
        raise CaptureEvidenceError("CAPTURE_AUTHENTICATION_FAILED") from error

    records = Counter()
    from test_recovery_isolation import ArchiveEvidence
    generation_evidence = ArchiveEvidence()
    byte_counts = Counter()
    hashes = {}
    stream_records = 0
    job_records = 0
    manifest = None
    offset = 0
    while offset < len(plain):
        if len(plain) - offset < 7:
            raise CaptureEvidenceError("CAPTURE_FRAME_TRUNCATED")
        kind, id_length, payload_length = struct.unpack_from(">BHI", plain, offset)
        offset += 7
        if (kind not in (1, 2) or (kind == 1 and not 1 <= id_length <= 128)
                or (kind == 2 and id_length != 0) or not 1 <= payload_length <= (
                    RECORD_LIMIT if kind == 1 else MANIFEST_LIMIT)):
            raise CaptureEvidenceError("CAPTURE_FRAME_LIMIT_OR_TYPE_INVALID")
        if id_length + payload_length > len(plain) - offset:
            raise CaptureEvidenceError("CAPTURE_FRAME_TRUNCATED")
        try:
            participant = plain[offset:offset + id_length].decode("utf-8", errors="strict")
        except UnicodeError as error:
            raise CaptureEvidenceError("CAPTURE_PARTICIPANT_ENCODING_INVALID") from error
        offset += id_length
        payload = plain[offset:offset + payload_length]
        offset += payload_length
        document = strict_object(payload)
        if kind == 2:
            if manifest is not None or offset != len(plain):
                raise CaptureEvidenceError("CAPTURE_MANIFEST_NOT_FINAL")
            if not MANIFEST_VALIDATOR.is_valid(document):
                raise CaptureEvidenceError("CAPTURE_MANIFEST_SCHEMA_INVALID")
            manifest = document
            continue
        if manifest is not None:
            raise CaptureEvidenceError("CAPTURE_RECORD_AFTER_MANIFEST")
        records[participant] += 1
        byte_counts[participant] += payload_length + 1
        hashes.setdefault(participant, hashlib.sha256()).update(payload + b"\n")
        if participant == "event.inputStreamCheckpoints":
            if not STREAM_VALIDATOR.is_valid(document):
                raise CaptureEvidenceError("CAPTURE_STREAM_SCHEMA_INVALID")
            stream_records += 1
        if participant == "project.packageJobs":
            if not JOB_ARCHIVE_VALIDATOR.is_valid(document):
                raise CaptureEvidenceError("CAPTURE_JOB_ARCHIVE_SCHEMA_INVALID")
            job_records += 1
        if participant == "project.recoveryGenerations":
            try:
                generation_evidence.append(document)
            except (ValueError, RecursionError) as error:
                raise generation_evidence_error(error) from error
    if manifest is None:
        raise CaptureEvidenceError("CAPTURE_MANIFEST_MISSING")
    if manifest["scope"] != "instance" or manifest["packageType"] != "full_backup":
        raise CaptureEvidenceError("CAPTURE_SCOPE_UNEXPECTED")
    try:
        generation_evidence.finish()
    except (ValueError, RecursionError) as error:
        raise generation_evidence_error(error) from error
    modules = [item["participantId"] for item in manifest["modules"]]
    entries = [item["participantId"] for item in manifest["entries"]]
    if (len(set(modules)) != len(modules) or len(set(entries)) != len(entries)
            or set(modules) != set(entries) or not set(records) <= set(entries)):
        raise CaptureEvidenceError("CAPTURE_PARTICIPANT_COVERAGE_INVALID")
    for entry in manifest["entries"]:
        participant = entry["participantId"]
        digest = hashes[participant].hexdigest() if participant in hashes else EMPTY_SHA256
        if (entry["recordCount"] != str(records[participant])
                or entry["uncompressedBytes"] != str(byte_counts[participant])
                or entry["sha256"] != digest):
            raise CaptureEvidenceError("CAPTURE_ENTRY_DIGEST_OR_COUNT_INVALID")
    return {
        "authenticated": True,
        "manifest_schema_valid": True,
        "participant_count": len(modules),
        "record_count": sum(records.values()),
        "event_stream_schema_record_count": stream_records,
        "package_job_schema_record_count": job_records,
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--capture", type=Path, help="Authenticate a C++ capture artifact in memory")
    parser.add_argument("--key-env", default="POWERCOMMSCADA_CAPTURE_KEY",
                        help="Name of the environment variable containing the 32-byte hex key")
    args = parser.parse_args()
    if args.capture:
        try:
            result = validate_capture(args.capture, args.key_env)
        except CaptureEvidenceError as error:
            print(str(error), file=sys.stderr)
            return 1
        print(json.dumps(result, sort_keys=True))
        return 0
    suite = unittest.defaultTestLoader.loadTestsFromTestCase(PackageV2SchemaTests)
    return 0 if unittest.TextTestRunner(verbosity=1).run(suite).wasSuccessful() else 1


if __name__ == "__main__":
    sys.exit(main())


if __name__ == "__main__":
    unittest.main()
