#!/usr/bin/env python3
"""Check that capacity evidence cannot report success for unvalidated output."""
import importlib.util
import json
import os
from pathlib import Path
import shlex
import shutil
import tempfile
import unittest

spec = importlib.util.spec_from_file_location("capacity_runner", Path(__file__).with_name("run_capacity_baseline.py"))
runner = importlib.util.module_from_spec(spec)
spec.loader.exec_module(runner)


class CapacityEvidenceTests(unittest.TestCase):
    def execute(self, payload, prefix, timeout=5, suffix=""):
        if os.name != "posix" or not shutil.which("sh"):
            self.skipTest("Native child process checks require a POSIX shell")
        # A copied Python distribution may need stdlib paths relative to its
        # original executable. Use a relocatable native shell as the fake target.
        command = "printf '%s\\n' " + shlex.quote(json.dumps(payload)) + suffix
        return runner.run_case(Path(shutil.which("sh")).resolve(), ["-c", command], prefix, timeout)

    def test_validated_result_and_separate_resource_evidence(self):
        with tempfile.TemporaryDirectory() as directory:
            prefix = Path(directory) / "case"
            result = self.execute({"validated": True, "complete": True, "samples": 32000}, prefix)
            self.assertEqual(result["result"]["samples"], 32000)
            self.assertTrue(prefix.with_suffix(".stdout.json").is_file())
            if result["resources"] is not None:
                self.assertGreater(result["resources"]["maxRssKiB"], 0)

    def test_unvalidated_output_fails_and_preserves_raw_evidence(self):
        with tempfile.TemporaryDirectory() as directory:
            prefix = Path(directory) / "case"
            with self.assertRaisesRegex(RuntimeError, "did not validate"):
                self.execute({"validated": False}, prefix)
            self.assertFalse(json.loads(prefix.with_suffix(".stdout.json").read_text())["validated"])

    def test_nonzero_exit_fails_even_if_output_claims_validated(self):
        with tempfile.TemporaryDirectory() as directory:
            with self.assertRaisesRegex(RuntimeError, "failed"):
                self.execute({"validated": True}, Path(directory) / "case", suffix="; exit 7")

    def test_incomplete_result_is_rejected(self):
        with tempfile.TemporaryDirectory() as directory:
            with self.assertRaisesRegex(RuntimeError, "did not validate"):
                self.execute({"validated": True, "complete": False}, Path(directory) / "case")

    def test_timeout_preserves_partial_output(self):
        with tempfile.TemporaryDirectory() as directory:
            prefix = Path(directory) / "case"
            with self.assertRaisesRegex(RuntimeError, "timed out"):
                self.execute({"partial": True}, prefix, timeout=.2, suffix="; sleep 5")
            self.assertIn("partial", prefix.with_suffix(".stdout.json").read_text())

    def test_comparison_rejects_missing_hash_and_mismatched_output(self):
        case = {"id": "trend", "component": "trend"}
        good = {"outputSha256": "a" * 64, "outcome": "reduced",
                "expectedOutcome": "reduced", "reductionSucceeded": True}
        with self.assertRaisesRegex(RuntimeError, "Missing or invalid"):
            runner.semantic_comparison(case, [{"result": good}, {"result": {}}])
        with self.assertRaisesRegex(RuntimeError, "output differs"):
            runner.semantic_comparison(case, [{"result": good},
                {"result": {**good, "outputSha256": "b" * 64}}])

    def test_comparison_requires_explicit_outcome_and_accepts_expected_rejection(self):
        case = {"id": "budget", "component": "trend"}
        with self.assertRaisesRegex(RuntimeError, "outcome"):
            runner.semantic_comparison(case, [{"result": {"outputSha256": "a" * 64}}] * 2)
        result = {"outputSha256": "a" * 64, "outcome": "insufficient_budget",
                  "expectedOutcome": "insufficient_budget", "reductionSucceeded": False}
        self.assertTrue(runner.semantic_comparison(case, [{"result": result}] * 2)["outputSha256Equal"])


if __name__ == "__main__":
    unittest.main()
