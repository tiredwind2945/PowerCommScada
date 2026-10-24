#!/usr/bin/env python3
"""Offline recovery isolation contracts; no key access or restore authority.

--response checks bounded native metadata. --archive checks bounded NDJSON
generation/chunk evidence without decrypting or printing identifiers/payloads.
"""
import argparse
import base64
import binascii
from copy import deepcopy
from datetime import datetime
import hashlib
import json
from pathlib import Path
import sys
import unittest

from jsonschema import Draft202012Validator
from test_package_v2 import LocalOnlyResolver, MANIFEST_VALIDATOR, manifest_fixture
from test_recovery_plan import FORMATS

ROOT = Path(__file__).resolve().parents[2]
CHUNK_LIMIT = 1024 * 1024
RECORD_CHUNK_LIMIT = 192
RECORD_LIMIT = RECORD_CHUNK_LIMIT * CHUNK_LIMIT
MANIFEST_LIMIT = 8 * CHUNK_LIMIT
EVIDENCE_LIMIT = 64 * CHUNK_LIMIT
EMPTY_SHA = hashlib.sha256(b"").hexdigest()


def validator(filename):
    schema = json.loads((ROOT / "contracts/package/v2" / filename).read_text(encoding="utf-8"))
    Draft202012Validator.check_schema(schema)
    return schema, Draft202012Validator(schema, resolver=LocalOnlyResolver.from_schema(schema), format_checker=FORMATS)


ARCHIVE_SCHEMA, ARCHIVE_VALIDATOR = validator("generation-archive.schema.json")
RESPONSE_SCHEMA, RESPONSE_VALIDATOR = validator("isolation-response.schema.json")


def canonical(value):
    return json.dumps(value, ensure_ascii=False, sort_keys=True, separators=(",", ":")).encode("utf-8")


def strict_json(raw):
    def pairs(items):
        result = {}
        for key, value in items:
            if key in result:
                raise ValueError("ISOLATION_DUPLICATE_FIELD")
            result[key] = value
        return result
    def constant(_):
        raise ValueError("ISOLATION_NONFINITE")
    return json.loads(raw, object_pairs_hook=pairs, parse_constant=constant)


def decoded(value, maximum):
    raw = base64.b64decode(value, validate=True)
    if not raw or len(raw) > maximum or base64.b64encode(raw).decode("ascii") != value:
        raise ValueError("ISOLATION_BASE64_INVALID")
    return raw


def generation_example(state="sealed"):
    manifest = manifest_fixture()
    manifest["projects"] = []
    manifest["packageId"] = "source-package"
    manifest["sourceDeploymentId"] = "source-deployment"
    manifest["sourceIdentityDomainId"] = "source-domain"
    manifest["entries"][0].update(recordCount="1", uncompressedBytes="5", sha256=hashlib.sha256(b"data\n").hexdigest())
    manifest["watermarks"][0].update(recordCount="1", contentSha256=manifest["entries"][0]["sha256"])
    raw_manifest = canonical(manifest)
    digest = hashlib.sha256(b"metadata").hexdigest()
    return {
        "generationId": "generation-1", "jobId": "job-1", "ownerActorId": "actor-1",
        "source": {"packageId": "source-package", "deploymentId": "source-deployment", "identityDomainId": "source-domain",
            "schemaVersion": 32, "encryptedSha256": digest, "manifestSha256": hashlib.sha256(raw_manifest).hexdigest(),
            "validationReportSha256": digest, "stagingReportSha256": digest, "catalogSha256": digest},
        "target": {"instanceId": "instance-1", "deploymentId": "target-deployment", "identityDomainId": "target-domain",
            "schemaVersion": 32, "inventorySha256": digest, "configurationSha256": digest, "identitySha256": digest, "authzVectorSha256": digest},
        "targetKeyReference": "target:recovery", "targetKeyVersion": "opaque-key-version-1", "planSha256": digest,
        "sourceManifest": base64.b64encode(raw_manifest).decode("ascii"), "blockers": ["RECOVERY_SQL_COMMIT_UNIMPLEMENTED"],
        "expectedRecords": "1", "expectedPayloadBytes": "4", "state": state, "rowVersion": "1",
        "writtenRecords": "1", "writtenPayloadBytes": "4", "writtenChunks": "1", "storedCiphertextBytes": "32",
        "encryptedChunksSha256": digest if state == "sealed" else "",
        "rejectionCode": "ISOLATION_CANCELLED" if state in ("cancelled", "interrupted") else "",
        "createdAt": "2026-10-13T06:00:00.000Z", "updatedAt": "2026-10-13T06:00:01.000Z",
    }


def chunk_example(record_bytes=4, index=1):
    count = (record_bytes + CHUNK_LIMIT - 1) // CHUNK_LIMIT
    size = min(CHUNK_LIMIT, record_bytes - (index - 1) * CHUNK_LIMIT)
    return {"schemaVersion": 1, "recordType": "chunk", "chunk": {
        "generationId": "generation-1", "recordOrdinal": "1", "participantId": "event.inputStreamCheckpoints",
        "recordBytes": str(record_bytes), "recordSha256": hashlib.sha256(b"data").hexdigest(),
        "chunkIndex": str(index), "chunkCount": str(count), "nonce": base64.b64encode(b"n" * 12).decode("ascii"),
        "ciphertext": base64.b64encode(b"c" * size).decode("ascii"), "tag": base64.b64encode(b"t" * 16).decode("ascii")}}


def header_example(state="sealed"):
    return {"schemaVersion": 1, "recordType": "generation", "generation": generation_example(state)}


def response_example(state="sealed"):
    generation = generation_example(state); generation.pop("sourceManifest")
    job_state = {"sealed": "isolated", "writing": "isolating", "cancelled": "cancelled", "interrupted": "interrupted"}[state]
    return {"schemaVersion": 1, "scope": "instance", "generation": generation,
        "job": {"jobId": "job-1", "state": job_state, "rowVersion": "5"}, "blockers": generation["blockers"].copy(),
        "isolatedDataPersisted": state == "sealed", "pendingRegistrationComplete": False, "liveDataInstalled": False, "activationEligible": False}


def check_generation(g, with_manifest):
    expected = int(g["expectedRecords"]); expected_bytes = int(g["expectedPayloadBytes"])
    written = int(g["writtenRecords"]); written_bytes = int(g["writtenPayloadBytes"])
    chunks = int(g["writtenChunks"]); stored = int(g["storedCiphertextBytes"])
    if written > expected or written_bytes > expected_bytes or written > chunks or chunks > RECORD_CHUNK_LIMIT * expected:
        raise ValueError("ISOLATION_PROGRESS_INVALID")
    if stored != written_bytes + 28 * chunks:
        raise ValueError("ISOLATION_STORAGE_BYTES_INVALID")
    final = g["encryptedChunksSha256"]
    if g["state"] == "sealed" or final:
        if written != expected or written_bytes != expected_bytes or (not expected and final != EMPTY_SHA):
            raise ValueError("ISOLATION_SEALED_COUNTS_INVALID")
    if datetime.strptime(g["createdAt"], "%Y-%m-%dT%H:%M:%S.%fZ") > datetime.strptime(g["updatedAt"], "%Y-%m-%dT%H:%M:%S.%fZ"):
        raise ValueError("ISOLATION_TIME_INVALID")
    if with_manifest:
        raw = decoded(g["sourceManifest"], MANIFEST_LIMIT)
        manifest = strict_json(raw)
        if not MANIFEST_VALIDATOR.is_valid(manifest) or canonical(manifest) != raw:
            raise ValueError("ISOLATION_MANIFEST_INVALID")
        if hashlib.sha256(raw).hexdigest() != g["source"]["manifestSha256"]:
            raise ValueError("ISOLATION_MANIFEST_DIGEST_INVALID")
        source = g["source"]
        if manifest["scope"] != "instance" or manifest["packageType"] != "full_backup" or manifest["formatVersion"] != 2:
            raise ValueError("ISOLATION_MANIFEST_SCOPE_INVALID")
        for field, name in (("packageId", "packageId"), ("sourceDeploymentId", "deploymentId"),
                ("sourceIdentityDomainId", "identityDomainId"), ("sourceSchemaVersion", "schemaVersion")):
            if manifest[field] != source[name]:
                raise ValueError("ISOLATION_MANIFEST_SOURCE_INVALID")
        count = sum(int(e["recordCount"]) for e in manifest["entries"])
        size = sum(int(e["uncompressedBytes"]) for e in manifest["entries"]) - count
        if count != expected or size != expected_bytes or size < 0:
            raise ValueError("ISOLATION_MANIFEST_BOUNDARY_INVALID")
        entries = {}
        for entry in manifest["entries"]:
            participant = entry["participantId"]
            records = int(entry["recordCount"])
            payload_bytes = int(entry["uncompressedBytes"]) - records
            if participant in entries or payload_bytes < 0:
                raise ValueError("ISOLATION_MANIFEST_ENTRY_INVALID")
            entries[participant] = (records, payload_bytes)
        return entries


def check_chunk(c):
    size = int(c["recordBytes"]); count = (size + CHUNK_LIMIT - 1) // CHUNK_LIMIT
    index = int(c["chunkIndex"])
    if int(c["chunkCount"]) != count or index > count:
        raise ValueError("ISOLATION_CHUNK_COORDINATE_INVALID")
    ciphertext = decoded(c["ciphertext"], CHUNK_LIMIT)
    if len(ciphertext) != min(CHUNK_LIMIT, size - (index - 1) * CHUNK_LIMIT):
        raise ValueError("ISOLATION_CHUNK_SIZE_INVALID")
    if len(decoded(c["nonce"], 12)) != 12 or len(decoded(c["tag"], 16)) != 16:
        raise ValueError("ISOLATION_AEAD_SHAPE_INVALID")
    return len(ciphertext)


def check_frame(frame):
    if not ARCHIVE_VALIDATOR.is_valid(frame):
        raise ValueError("ISOLATION_ARCHIVE_SCHEMA_INVALID")
    if frame["recordType"] == "generation": return check_generation(frame["generation"], True)
    check_chunk(frame["chunk"])


def check_response(report):
    if not RESPONSE_VALIDATOR.is_valid(report):
        raise ValueError("ISOLATION_RESPONSE_SCHEMA_INVALID")
    g = report["generation"]; check_generation(g, False)
    if g["jobId"] != report["job"]["jobId"] or g["blockers"] != report["blockers"]:
        raise ValueError("ISOLATION_RESPONSE_BINDING_INVALID")
    pair = {"writing": "isolating", "sealed": "isolated", "cancelled": "cancelled", "interrupted": "interrupted"}
    if report["job"]["state"] != pair[g["state"]]:
        raise ValueError("ISOLATION_RESPONSE_STATE_INVALID")


class ArchiveEvidence:
    def __init__(self): self.generations = {}; self.last = None
    def append(self, frame):
        entries = check_frame(frame)
        if frame["recordType"] == "generation":
            g = frame["generation"]; key = g["generationId"]
            if key in self.generations: raise ValueError("ISOLATION_HEADER_DUPLICATE")
            self.generations[key] = {"header": g, "entries": entries, "observed": {}, "digest": hashlib.sha256(),
                "chunks": 0, "bytes": 0, "records": 0, "last": None}
            return
        c = frame["chunk"]; group = self.generations.get(c["generationId"])
        if group is None: raise ValueError("ISOLATION_CHUNK_HEADER_MISSING")
        declared = group["entries"].get(c["participantId"])
        if declared is None: raise ValueError("ISOLATION_SOURCE_PARTICIPANT_UNDECLARED")
        previous = group["last"]
        ordinal = int(c["recordOrdinal"])
        index = int(c["chunkIndex"])
        if ordinal > int(group["header"]["expectedRecords"]): raise ValueError("ISOLATION_RECORD_ORDINAL_INVALID")
        if previous is None:
            if ordinal != 1 or index != 1: raise ValueError("ISOLATION_CHUNK_ORDER_INVALID")
        elif ordinal == int(previous["recordOrdinal"]):
            if index != int(previous["chunkIndex"]) + 1 or any(c[k] != previous[k] for k in ("participantId", "recordBytes", "recordSha256", "chunkCount")):
                raise ValueError("ISOLATION_CHUNK_ORDER_INVALID")
        elif ordinal != int(previous["recordOrdinal"]) + 1 or previous["chunkIndex"] != previous["chunkCount"] or index != 1:
            raise ValueError("ISOLATION_CHUNK_ORDER_INVALID")
        observed = group["observed"].setdefault(c["participantId"], [0, 0])
        if index == 1 and (observed[0] >= declared[0] or int(c["recordBytes"]) > declared[1] - observed[1]):
            raise ValueError("ISOLATION_SOURCE_PARTICIPANT_LIMIT")
        ciphertext_bytes = check_chunk(c)
        if ciphertext_bytes > declared[1] - observed[1]: raise ValueError("ISOLATION_SOURCE_PARTICIPANT_LIMIT")
        observed[1] += ciphertext_bytes
        group["digest"].update(canonical(frame) + b"\n"); group["chunks"] += 1; group["bytes"] += ciphertext_bytes
        if c["chunkIndex"] == c["chunkCount"]:
            group["records"] += 1; observed[0] += 1
        group["last"] = {k: c[k] for k in ("recordOrdinal", "participantId", "recordBytes", "recordSha256", "chunkIndex", "chunkCount")}
    def finish(self):
        for group in self.generations.values():
            g = group["header"]
            if (group["chunks"], group["bytes"], group["records"]) != (int(g["writtenChunks"]), int(g["writtenPayloadBytes"]), int(g["writtenRecords"])):
                raise ValueError("ISOLATION_ARCHIVE_COUNT_INVALID")
            if g["encryptedChunksSha256"] and group["digest"].hexdigest() != g["encryptedChunksSha256"]:
                raise ValueError("ISOLATION_ARCHIVE_DIGEST_INVALID")
            if g["encryptedChunksSha256"]:
                for participant, boundary in group["entries"].items():
                    if tuple(group["observed"].get(participant, (0, 0))) != boundary:
                        raise ValueError("ISOLATION_SOURCE_PARTICIPANT_COUNT_INVALID")


class IsolationContractTests(unittest.TestCase):
    def reject(self, value, response=False): self.assertFalse((RESPONSE_VALIDATOR if response else ARCHIVE_VALIDATOR).is_valid(value))
    def test_capacity_upgrade_preserves_legacy_ddl_and_packet_size(self):
        for vendor in ("mysql", "kingbase", "dameng"):
            directory = ROOT / "server/persistence/migrations" / vendor
            legacy = (directory / "0032_04_recovery_chunks.sql").read_text(encoding="utf-8")
            upgrade = (directory / "0035_01_recovery_record_capacity.sql").read_text(encoding="utf-8")
            self.assertIn("record_bytes BETWEEN 1 AND 16777216", legacy)
            self.assertIn("chunk_count BETWEEN 1 AND 16", legacy)
            self.assertIn("record_bytes BETWEEN 1 AND 201326592", upgrade)
            self.assertIn("chunk_count BETWEEN 1 AND 192 AND chunk_index BETWEEN 1 AND chunk_count", upgrade)
            self.assertNotIn("ciphertext", upgrade)
    def test_examples_and_exact_output_layers(self):
        check_frame(header_example()); check_frame(chunk_example()); check_response(response_example())
        self.assertEqual(len(response_example()), 9)
        for field in ("sourceManifest", "artifactId", "sessionId", "grantId", "key", "path", "approved"):
            value = response_example(); value["generation"][field] = "untrusted"; self.reject(value, True)
        for frame in (header_example(), chunk_example()):
            for field in ("approved", "key", "privateKey", "sql", "path", "executionEligible"):
                changed = deepcopy(frame); changed[field] = "untrusted"; self.reject(changed)
                changed = deepcopy(frame)
                node = changed[changed["recordType"]]; node[field] = "untrusted"; self.reject(changed)
    def test_required_and_version_fields_are_exact(self):
        for frame in (header_example(), chunk_example()):
            for version in (0, 2, "1", True):
                changed = deepcopy(frame); changed["schemaVersion"] = version; self.reject(changed)
            for field in list(frame):
                changed = deepcopy(frame); del changed[field]; self.reject(changed)
            for field in list(frame[frame["recordType"]]):
                changed = deepcopy(frame); del changed[changed["recordType"]][field]; self.reject(changed)
    def test_source_and_target_versions_do_not_claim_legacy_sql_support(self):
        for version in range(30, 46):
            with self.subTest(source=version):
                value = response_example(); value["generation"]["source"]["schemaVersion"] = version
                check_response(value)
                self.assertIs(value["liveDataInstalled"], False)
                self.assertIs(value["activationEligible"], False)
                frame = header_example(); generation = frame["generation"]
                manifest = strict_json(decoded(generation["sourceManifest"], MANIFEST_LIMIT))
                manifest["sourceSchemaVersion"] = version
                raw = canonical(manifest)
                generation["sourceManifest"] = base64.b64encode(raw).decode("ascii")
                generation["source"].update(schemaVersion=version, manifestSha256=hashlib.sha256(raw).hexdigest())
                check_frame(frame)
        for version in range(31, 46):
            with self.subTest(target=version):
                value = response_example(); value["generation"]["target"]["schemaVersion"] = version
                check_response(value)
                frame = header_example(); frame["generation"]["target"]["schemaVersion"] = version
                check_frame(frame)
        for node, versions in (("source", (0, 29, 46, 100, "32", "unknown", True, None)),
                               ("target", (0, 29, 30, 46, 100, "32", "unknown", True, None))):
            for version in versions:
                with self.subTest(rejected=node, version=version):
                    value = response_example(); value["generation"][node]["schemaVersion"] = version; self.reject(value, True)
                    frame = header_example(); frame["generation"][node]["schemaVersion"] = version; self.reject(frame)
        # New supported provenance still has to match the original manifest;
        # accepting metadata does not grant installation or rewrite old bytes.
        for version in (43, 44, 45):
            frame = header_example(); frame["generation"]["source"]["schemaVersion"] = version
            with self.subTest(manifest_mismatch=version), self.assertRaisesRegex(ValueError, "ISOLATION_MANIFEST_SOURCE_INVALID"):
                check_frame(frame)
    def test_states_and_flags_never_claim_installation_or_activation(self):
        for state in ("writing", "sealed", "cancelled", "interrupted"):
            check_response(response_example(state))
            wrong = response_example(state); wrong["isolatedDataPersisted"] = not wrong["isolatedDataPersisted"]; self.reject(wrong, True)
        for field in ("pendingRegistrationComplete", "liveDataInstalled", "activationEligible"):
            for value in (True, 1, "false", None):
                report = response_example(); report[field] = value; self.reject(report, True)
        for state in ("pending_activation", "active", "imported"):
            frame = header_example(); frame["generation"]["state"] = state; self.reject(frame)
    def test_persisted_versions_and_ascii_ids_are_bounded(self):
        for value in ("0", "01", "+1", "1\n", str(2**64), 1, True):
            frame = header_example(); frame["generation"]["rowVersion"] = value; self.reject(frame)
        for field, limit in (("generationId", 64), ("jobId", 64), ("ownerActorId", 64), ("targetKeyReference", 256), ("targetKeyVersion", 128)):
            for value in ("", "a" * (limit + 1), "../key", "id\n", "主体"):
                frame = header_example(); frame["generation"][field] = value; self.reject(frame)
    def test_count_byte_hardcaps_and_decimal_canonicality(self):
        caps = {"expectedRecords": 100000000, "writtenRecords": 100000000, "writtenChunks": 100000000,
            "expectedPayloadBytes": 10 * 1024**3, "writtenPayloadBytes": 10 * 1024**3, "storedCiphertextBytes": 20 * 1024**3}
        for field, limit in caps.items():
            frame = header_example(); frame["generation"][field] = str(limit); self.assertTrue(ARCHIVE_VALIDATOR.is_valid(frame))
            for value in (str(limit + 1), "00", "1e1", "1\n", -1, True):
                frame = header_example(); frame["generation"][field] = value; self.reject(frame)
    def test_progress_storage_and_partial_record_consistency(self):
        for field, value in (("writtenRecords", "2"), ("writtenPayloadBytes", "5"), ("writtenChunks", str(RECORD_CHUNK_LIMIT + 1)), ("storedCiphertextBytes", "33")):
            g = generation_example(); g[field] = value
            with self.assertRaises(ValueError): check_generation(g, True)
        g = generation_example("writing"); g.update(writtenRecords="0", writtenPayloadBytes="1", storedCiphertextBytes="29")
        check_generation(g, True)
    def test_final_evidence_survives_cancel_without_live_qualification(self):
        report = response_example("cancelled"); report["generation"]["encryptedChunksSha256"] = "a" * 64; check_response(report)
        report["generation"]["writtenRecords"] = "0"
        with self.assertRaises(ValueError): check_response(report)
        frame = header_example("writing"); frame["generation"]["encryptedChunksSha256"] = "a" * 64; self.reject(frame)
        for state in ("writing", "sealed"):
            frame = header_example(state); frame["generation"]["rejectionCode"] = "ERROR"; self.reject(frame)
        for state in ("cancelled", "interrupted"):
            frame = header_example(state); frame["generation"]["rejectionCode"] = ""; self.reject(frame)
    def test_source_manifest_is_canonical_bound_metadata(self):
        for transform in (lambda m: m.update(sourceDeploymentId="other"), lambda m: m.update(password="secret"),
                lambda m: m["entries"][0].update(recordCount="2")):
            g = generation_example(); m = strict_json(decoded(g["sourceManifest"], MANIFEST_LIMIT)); transform(m)
            raw = canonical(m); g["sourceManifest"] = base64.b64encode(raw).decode("ascii"); g["source"]["manifestSha256"] = hashlib.sha256(raw).hexdigest()
            with self.assertRaises(ValueError): check_generation(g, True)
        g = generation_example(); raw = json.dumps(strict_json(decoded(g["sourceManifest"], MANIFEST_LIMIT)), indent=2).encode()
        g["sourceManifest"] = base64.b64encode(raw).decode("ascii"); g["source"]["manifestSha256"] = hashlib.sha256(raw).hexdigest()
        with self.assertRaises(ValueError): check_generation(g, True)
    def test_base64_is_canonical_and_nonce_tag_sizes_exact(self):
        for field in ("nonce", "ciphertext", "tag"):
            for value in ("", "Zg==\n", "Zh==", "a b", "====", "用户"):
                frame = chunk_example(); frame["chunk"][field] = value; self.reject(frame)
        frame = chunk_example(); frame["chunk"]["ciphertext"] = base64.b64encode(b"c" * (CHUNK_LIMIT + 1)).decode(); self.reject(frame)
    def test_fragment_boundaries_and_last_chunk_size(self):
        check_frame(chunk_example(CHUNK_LIMIT + 1, 1)); check_frame(chunk_example(CHUNK_LIMIT + 1, 2))
        check_frame(chunk_example(16 * CHUNK_LIMIT + 1, 17))
        check_frame(chunk_example(RECORD_LIMIT, RECORD_CHUNK_LIMIT))
        for field, value in (("recordBytes", str(RECORD_LIMIT + 1)), ("chunkIndex", 0), ("chunkCount", str(RECORD_CHUNK_LIMIT + 1)), ("chunkCount", True)):
            frame = chunk_example(); frame["chunk"][field] = value; self.reject(frame)
        frame = chunk_example(); frame["chunk"]["chunkCount"] = "2"
        with self.assertRaises(ValueError): check_frame(frame)
        frame = chunk_example(); frame["chunk"]["ciphertext"] = base64.b64encode(b"c").decode()
        with self.assertRaises(ValueError): check_frame(frame)
    def test_chunk_coordinates_are_strict_canonical_decimal_strings(self):
        for field in ("chunkIndex", "chunkCount"):
            for value in (0, 1, 192, 1.0, True, "", "0", "01", "193", "+1", "1.0", "1\n", " 1", "١"):
                frame = chunk_example(); frame["chunk"][field] = value; self.reject(frame)
        for count in range(1, RECORD_CHUNK_LIMIT + 1):
            frame = chunk_example((count - 1) * CHUNK_LIMIT + 1, count)
            check_frame(frame)
    def test_record_byte_schema_matches_arithmetic_at_every_decimal_branch(self):
        schema = {"$ref": "#/$defs/recordBytes", "$defs": ARCHIVE_SCHEMA["$defs"]}
        bounded = Draft202012Validator(schema)
        values = {0, 1, 16 * CHUNK_LIMIT, 16 * CHUNK_LIMIT + 1, RECORD_LIMIT - 1, RECORD_LIMIT, RECORD_LIMIT + 1}
        for width in range(1, 10):
            boundary = RECORD_LIMIT // 10**width * 10**width
            values.update((boundary - 1, boundary, boundary + 1, 10**width - 1, 10**width))
        for value in values:
            self.assertEqual(bounded.is_valid(str(value)), 1 <= value <= RECORD_LIMIT, value)
    def test_blockers_and_response_bindings_remain_explicit(self):
        for blockers in ([], ["APPROVED"], ["RECOVERY_SQL_COMMIT_UNIMPLEMENTED"] * 2):
            frame = header_example(); frame["generation"]["blockers"] = blockers; self.reject(frame)
        report = response_example(); report["job"]["jobId"] = "other"
        with self.assertRaises(ValueError): check_response(report)
        report = response_example(); report["job"]["state"] = "pending_activation"
        with self.assertRaises(ValueError): check_response(report)
    def test_archive_stream_counts_digest_order_and_header_closed(self):
        chunk = chunk_example(); header = header_example()
        header["generation"]["encryptedChunksSha256"] = hashlib.sha256(canonical(chunk) + b"\n").hexdigest()
        evidence = ArchiveEvidence(); evidence.append(header); evidence.append(chunk); evidence.finish()
        for frames in ((chunk,), (header, header), (header, chunk, chunk), (header,)):
            with self.assertRaises(ValueError):
                evidence = ArchiveEvidence()
                for frame in frames: evidence.append(frame)
                evidence.finish()
        changed = deepcopy(header); changed["generation"]["encryptedChunksSha256"] = "a" * 64
        evidence = ArchiveEvidence(); evidence.append(changed); evidence.append(chunk)
        with self.assertRaises(ValueError): evidence.finish()
    def test_archive_source_participant_and_partition_boundaries(self):
        header = header_example(); chunk = chunk_example()
        chunk["chunk"]["participantId"] = "project.metadata"
        evidence = ArchiveEvidence(); evidence.append(header)
        with self.assertRaisesRegex(ValueError, "SOURCE_PARTICIPANT_UNDECLARED"): evidence.append(chunk)

        manifest = strict_json(decoded(header["generation"]["sourceManifest"], MANIFEST_LIMIT))
        other = "project.metadata"
        manifest["modules"].append({"participantId": other, "schemaVersion": 1, "required": True})
        manifest["entries"].append({"path": "records/project.metadata.ndjson", "participantId": other,
            "recordCount": "0", "uncompressedBytes": "0", "sha256": EMPTY_SHA})
        manifest["watermarks"].append({"participantId": other, "projectId": "", "nodeId": "", "streamId": "",
            "nextSequence": "0", "recordCount": "0", "contentSha256": EMPTY_SHA})
        raw = canonical(manifest); header["generation"]["sourceManifest"] = base64.b64encode(raw).decode()
        header["generation"]["source"]["manifestSha256"] = hashlib.sha256(raw).hexdigest()
        evidence = ArchiveEvidence(); evidence.append(header)
        with self.assertRaisesRegex(ValueError, "SOURCE_PARTICIPANT_LIMIT"): evidence.append(chunk)

        for entry in manifest["entries"]: entry.update(recordCount="1", uncompressedBytes="3")
        for watermark in manifest["watermarks"]: watermark["recordCount"] = "1"
        raw = canonical(manifest); header["generation"].update(sourceManifest=base64.b64encode(raw).decode(),
            expectedRecords="2", writtenRecords="2", writtenChunks="2", storedCiphertextBytes="60")
        header["generation"]["source"]["manifestSha256"] = hashlib.sha256(raw).hexdigest()
        first = chunk_example(2); second = chunk_example(2)
        second["chunk"].update(recordOrdinal="2", participantId=other)
        header["generation"]["encryptedChunksSha256"] = hashlib.sha256(canonical(first) + b"\n" + canonical(second) + b"\n").hexdigest()
        evidence = ArchiveEvidence(); evidence.append(header); evidence.append(first); evidence.append(second); evidence.finish()
        second["chunk"]["participantId"] = first["chunk"]["participantId"]
        header["generation"]["encryptedChunksSha256"] = hashlib.sha256(canonical(first) + b"\n" + canonical(second) + b"\n").hexdigest()
        evidence = ArchiveEvidence(); evidence.append(header); evidence.append(first)
        with self.assertRaisesRegex(ValueError, "SOURCE_PARTICIPANT_LIMIT"): evidence.append(second)
    def test_archive_manifest_entry_ids_and_payload_budgets_are_independent(self):
        g = generation_example()
        manifest = strict_json(decoded(g["sourceManifest"], MANIFEST_LIMIT))
        duplicate = deepcopy(manifest["entries"][0]); duplicate["sha256"] = "b" * 64
        manifest["entries"].append(duplicate)
        raw = canonical(manifest); g.update(sourceManifest=base64.b64encode(raw).decode(),
            expectedRecords="2", expectedPayloadBytes="8", writtenRecords="2", writtenPayloadBytes="8", writtenChunks="2", storedCiphertextBytes="64")
        g["source"]["manifestSha256"] = hashlib.sha256(raw).hexdigest()
        with self.assertRaises(ValueError): check_generation(g, True)
        manifest["entries"][0].update(uncompressedBytes="0")
        manifest["entries"][1].update(participantId="project.metadata", path="records/project.metadata.ndjson", recordCount="0", uncompressedBytes="5")
        raw = canonical(manifest); g.update(sourceManifest=base64.b64encode(raw).decode(),
            expectedRecords="1", expectedPayloadBytes="4", writtenRecords="1", writtenPayloadBytes="4", writtenChunks="1", storedCiphertextBytes="32")
        g["source"]["manifestSha256"] = hashlib.sha256(raw).hexdigest()
        with self.assertRaisesRegex(ValueError, "MANIFEST_ENTRY_INVALID"): check_generation(g, True)
    def test_timestamp_and_duplicate_json_reject(self):
        for value in ("2026-02-29T00:00:00.000Z", "2026-10-13T06:00:00Z", "2026-10-13T06:00:00.000Z\n"):
            frame = header_example(); frame["generation"]["createdAt"] = value; self.reject(frame)
        g = generation_example(); g["createdAt"] = "2026-10-13T07:00:00.000Z"
        with self.assertRaises(ValueError): check_generation(g, True)
        with self.assertRaises(ValueError): strict_json(b'{"schemaVersion":1,"schemaVersion":1}')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--response", type=Path); parser.add_argument("--archive", type=Path)
    args, rest = parser.parse_known_args()
    if args.response or args.archive:
        try:
            if args.response:
                with args.response.open("rb") as source: raw = source.read(RECORD_LIMIT + 1)
                if len(raw) > RECORD_LIMIT: raise ValueError("ISOLATION_RESPONSE_LIMIT")
                check_response(strict_json(raw))
            if args.archive:
                evidence = ArchiveEvidence(); total = 0
                with args.archive.open("rb") as source:
                    while True:
                        raw = source.readline(RECORD_LIMIT + 1)
                        if not raw: break
                        total += len(raw)
                        if len(raw) > RECORD_LIMIT or total > EVIDENCE_LIMIT: raise ValueError("ISOLATION_EVIDENCE_LIMIT")
                        evidence.append(strict_json(raw))
                evidence.finish()
        except (ValueError, OSError, RecursionError, binascii.Error):
            print("Recovery isolation evidence rejected", file=sys.stderr); return 2
        print("Recovery isolation evidence conforms; no installation or activation authority"); return 0
    result = unittest.main(argv=[sys.argv[0], *rest], exit=False)
    return 0 if result.result.wasSuccessful() else 1


if __name__ == "__main__": raise SystemExit(main())
