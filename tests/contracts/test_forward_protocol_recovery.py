"""Internal Forward recovery messages must remain bounded and explicit."""
import copy
import json
from pathlib import Path
import unittest

import jsonschema

ROOT = Path(__file__).resolve().parents[2]
SCHEMA = json.loads((ROOT / "contracts/forward/v1/protocol-control-recovery.schema.json").read_text())
VALIDATOR = jsonschema.Draft202012Validator(SCHEMA, format_checker=jsonschema.FormatChecker())


class ForwardProtocolRecoveryContract(unittest.TestCase):
    def query(self):
        return dict(protocolVersion=1, messageType="ProtocolControlJournalQuery",
                    requestId="11111111-1111-4111-8111-111111111111", projectId="p", commandId="c",
                    nodeId="n", instanceId="i", sessionEpoch="7", requestSha256="a" * 64)

    def release(self):
        return self.query() | dict(messageType="ProtocolControlReleaseRequest", releaseId="release-1",
            reviewVersion="1", expectedJournalVersion="4", expectedJournalSha256="b" * 64,
            releaseSha256="c" * 64, deadline="2026-10-23T01:00:00.000Z")

    def test_query_is_read_only_identity_only(self):
        VALIDATOR.validate(self.query())
        for key, value in [("approved", True), ("targetKey", "browser-target"), ("releaseId", "release-1")]:
            with self.subTest(key=key), self.assertRaises(jsonschema.ValidationError):
                VALIDATOR.validate(self.query() | {key: value})

    def test_release_requires_frozen_evidence_and_current_identity(self):
        VALIDATOR.validate(self.release())
        for key in self.release():
            body = self.release()
            del body[key]
            with self.subTest(key=key), self.assertRaises(jsonschema.ValidationError):
                VALIDATOR.validate(body)
        for key, value in [("reviewVersion", 1), ("sessionEpoch", "0"), ("releaseSha256", "a" * 63)]:
            with self.subTest(key=key), self.assertRaises(jsonschema.ValidationError):
                VALIDATOR.validate(self.release() | {key: value})

    def test_challenge_uses_a_separate_nonce_and_explicit_grant(self):
        check = self.release() | dict(messageType="ProtocolControlReleaseAuthorizationCheck",
                                     authorizationId="22222222-2222-4222-8222-222222222222")
        VALIDATOR.validate(check)
        result = check | dict(messageType="ProtocolControlReleaseAuthorizationResult", authorized=True,
                              grantUntil="2026-10-23T00:59:59.000Z")
        VALIDATOR.validate(result)
        with self.assertRaises(jsonschema.ValidationError):
            VALIDATOR.validate(result | {"actorApproved": True})
        with self.assertRaises(jsonschema.ValidationError):
            VALIDATOR.validate(check | {"authorizationId": "not-a-nonce"})

    def test_absent_record_and_unknown_result_are_explicit(self):
        result = self.query() | dict(messageType="ProtocolControlJournalResult", available=True, found=False,
            journalId="", journalVersion="0", journalSha256="", record={}, reasonCode="")
        VALIDATOR.validate(result)
        released = self.release() | dict(messageType="ProtocolControlReleaseResult", persisted=False, released=False,
            record={}, journalVersion="0", journalSha256="", reasonCode="CONTROL_RELEASE_PERSISTENCE_UNKNOWN")
        VALIDATOR.validate(released)
        with self.assertRaises(jsonschema.ValidationError):
            VALIDATOR.validate(released | {"released": "true"})


if __name__ == "__main__":
    unittest.main()
