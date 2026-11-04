"""Capture acceptance policy checks; never start a database or product process."""

# Explicit test support paths; no production import depends on these modules.
import sys
from pathlib import Path
_test_root = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(_test_root / "tests/support"))
sys.path.insert(0, str(_test_root / "tests/acceptance"))
from copy import deepcopy
import contextlib
import io
import json
from pathlib import Path
import secrets
import struct
import tempfile
import unittest

from cryptography.hazmat.primitives.ciphers.aead import AESGCM

import run_package_snapshot_mysql as runner


class SnapshotRunnerPolicyTests(unittest.TestCase):
    def test_focus_modes_preserve_cli_and_are_mutually_exclusive(self):
        modes = ("capture-only", "snapshot-only", "storage-transaction-only", "project-installation-only")
        parser = runner.argument_parser()
        for selected in modes:
            args = parser.parse_args(["--build-dir", "/fixture", "--" + selected])
            for mode in modes:
                self.assertEqual(getattr(args, mode.replace("-", "_")), mode == selected)
        with contextlib.redirect_stderr(io.StringIO()), self.assertRaises(SystemExit):
            parser.parse_args(["--build-dir", "/fixture", "--capture-only", "--storage-transaction-only"])

    def report(self):
        return {"sourceSchemaVersion": "54", "scope": "instance",
                "participants": [{"participantId": item, "recordCount": "0"}
                                 for item in sorted(runner.expected_participants(54))]}

    def test_current_capture_requires_exact_current_participant_inventory(self):
        report = self.report()
        self.assertEqual(len(report["participants"]), 69)
        runner.validate_capture_report(report, deepcopy(report))
        for mode in ("missing", "duplicate", "replacement", "extra"):
            altered = deepcopy(report)
            if mode == "missing":
                altered["participants"].pop()
            elif mode == "duplicate":
                altered["participants"][-1] = altered["participants"][0]
            elif mode == "replacement":
                altered["participants"][-1]["participantId"] = "unknown.replacement"
            else:
                altered["participants"].append({"participantId": "unknown.extra"})
            with self.subTest(mode=mode), self.assertRaises(RuntimeError):
                runner.validate_capture_report(altered, deepcopy(altered))

    def test_old_and_future_captures_cannot_pass_the_current_acceptance(self):
        for version in ("30", "36", "44", "46", "100", 45):
            report = self.report()
            report["sourceSchemaVersion"] = version
            with self.subTest(version=version), self.assertRaises(RuntimeError):
                runner.validate_capture_report(report, deepcopy(report))
        report = self.report()
        verified = deepcopy(report)
        verified["scope"] = "project"
        with self.assertRaises(RuntimeError):
            runner.validate_capture_report(report, verified)

    def test_legacy_participant_boundaries_remain_explicit(self):
        # These inventory assertions supplement the existing C++ legacy codec,
        # manifest and authenticated-source tests; they do not relabel a modern
        # capture as an older supported source or claim binary compatibility.
        counts = {30: 31, 31: 32, 32: 33, 33: 35, 34: 35, 35: 35, 36: 36,
                  37: 40, 38: 42, 39: 47, 40: 48, 41: 49, 42: 49,
                  43: 52, 44: 54, 45: 55, 46: 55, 47: 56, 48: 57, 49: 59, 50: 63, 51: 66, 52: 68, 53: 69, 54: 69}
        for version, count in counts.items():
            with self.subTest(version=version):
                self.assertEqual(len(runner.expected_participants(version)), count)
                if version > 30:
                    self.assertLessEqual(runner.expected_participants(version - 1),
                                         runner.expected_participants(version))
        for invalid in (29, 54, 100, "50", True, None):
            with self.subTest(version=invalid), self.assertRaises(RuntimeError):
                runner.expected_participants(invalid)

    def test_authenticated_negative_evidence_preserves_record_stream(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            key = secrets.token_bytes(32)
            cipher = AESGCM(key)
            record = b"typed record bytes"
            participant = b"project.metadata"
            prefix = struct.pack(">BHI", 1, len(participant), len(record)) + participant + record
            manifest = json.dumps({"sourceSchemaVersion": 45, "recordDigest": "unchanged"}).encode()
            plain = prefix + struct.pack(">BHI", 2, 0, len(manifest)) + manifest
            header = b"PCSPKG2\n" + secrets.token_bytes(12)
            source = root / "source.pcspkg"
            source.write_bytes(header + cipher.encrypt(header[8:20], plain, header))
            for version in (54, 100):
                target = root / f"future-{version}.pcspkg"
                runner.unsupported_source_capture(source, target, key.hex(), version)
                sealed = target.read_bytes()
                modified = cipher.decrypt(sealed[8:20], sealed[20:], sealed[:20])
                self.assertEqual(modified[:len(prefix)], prefix)
                payload = json.loads(modified[len(prefix) + 7:])
                self.assertEqual(payload, {"sourceSchemaVersion": version, "recordDigest": "unchanged"})
                self.assertEqual(target.stat().st_mode & 0o777, 0o600)
            for version in (30, 36, 37, 44, 45, 47, "46", True):
                target = root / "must-not-exist.pcspkg"
                with self.subTest(version=version), self.assertRaises(RuntimeError):
                    runner.unsupported_source_capture(source, target, key.hex(), version)
                self.assertFalse(target.exists())


if __name__ == "__main__":
    unittest.main()
