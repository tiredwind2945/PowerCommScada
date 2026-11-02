#!/usr/bin/env python3
"""Evidence gates must reject lowered input, lost work and false acceptance."""

# Explicit test support paths; no production import depends on these modules.
import sys
from pathlib import Path
_test_root = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(_test_root / "tests/support"))
sys.path.insert(0, str(_test_root / "tests/acceptance"))
import copy
import json
from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
import run_realtime_sustained as runner


class SustainedEvidenceTests(unittest.TestCase):
    def setUp(self):
        self.case = {"id": "probe", "args": [
            "--partitions", "2", "--points-per-partition", "100",
            "--updates-per-batch", "64", "--writers", "1", "--readers", "1",
            "--duration-ms", "1000", "--rate", "10000", "--peak-rate", "20000",
            "--peak-start-ms", "400", "--peak-duration-ms", "200",
            "--backlog-batches", "4", "--drain-ms", "200", "--latency-budget-ms", "20"]}
        self.result = {
            "schemaVersion": 1, "scope": "component-sustained", "systemAcceptance": False,
            "complete": True, "validated": True, "capacityTargetMet": True,
            "parameters": {"partitions": 2, "pointsPerPartition": 100, "updatesPerBatch": 64,
                           "writers": 1, "readers": 1, "durationMs": 1000,
                           "rate": 10000, "peakRate": 20000, "peakStartMs": 400,
                           "peakDurationMs": 200, "backlogBatches": 4,
                           "drainMs": 200, "latencyBudgetMs": 20},
            "updates": {"offered": 12000, "admitted": 12000, "applied": 12000,
                        "rejected": 0, "pending": 0, "steadyApplied": 12000,
                        "drainApplied": 0, "steadyDurationMs": 1000, "actualDrainMs": 1.2},
            "validation": {"pointsChecked": 200, "uniquePointIds": 200,
                           "concurrentReadChecks": 80, "retainedSnapshotsChecked": 80,
                           "readers": [{"concurrentReadChecks": 80, "retainedSnapshotsChecked": 80,
                                        "heldViewsOverlappingWrites": 2}]},
            "latency": {"scheduledToApplied": {"p99Microseconds": 500, "samples": 12000},
                        "applyBatch": {"samples": 188}, "batchEarliestPointAssemblyWait": {"samples": 188}},
            "windows": [{"offered": 12000, "applied": 12000, "rejected": 0}],
        }

    def test_validated_probe_can_meet_component_gate_only(self):
        checked = runner.check_result(self.case, self.result)
        self.assertTrue(checked["componentTargetMet"])
        self.assertFalse(checked["systemAcceptance"])

    def test_explicit_overload_remains_complete_evidence_without_passing_target(self):
        self.result["updates"].update(admitted=10000, applied=9800, rejected=2000, pending=200)
        self.result["updates"].update(steadyApplied=9700, drainApplied=100)
        self.result["latency"]["scheduledToApplied"]["samples"] = 9800
        self.result["windows"] = [{"offered": 12000, "applied": 9800, "rejected": 2000}]
        self.result["capacityTargetMet"] = False
        self.assertFalse(runner.check_result(self.case, self.result)["componentTargetMet"])

    def test_lowering_offered_rate_cannot_hide_overload(self):
        self.result["updates"].update(offered=10000, admitted=10000, applied=10000)
        with self.assertRaisesRegex(ValueError, "Offered load"):
            runner.check_result(self.case, self.result)

    def test_lost_or_duplicated_work_fails_conservation(self):
        self.result["updates"]["applied"] -= 1
        with self.assertRaisesRegex(ValueError, "does not conserve"):
            runner.check_result(self.case, self.result)

    def test_p99_missing_nonfinite_or_exceeding_budget_cannot_pass(self):
        for value in [float("nan"), float("inf"), -1, "500"]:
            with self.subTest(value=value):
                self.result["latency"]["scheduledToApplied"]["p99Microseconds"] = value
                with self.assertRaisesRegex(ValueError, "Invalid scheduled"):
                    runner.check_result(self.case, self.result)
        self.result["latency"]["scheduledToApplied"]["p99Microseconds"] = 20001
        with self.assertRaisesRegex(ValueError, "gate disagrees"):
            runner.check_result(self.case, self.result)

    def test_semantic_failure_scope_and_incomplete_are_not_acceptance(self):
        for field, value in [("validated", False), ("complete", False),
                             ("systemAcceptance", True), ("scope", "product")]:
            result = copy.deepcopy(self.result)
            result[field] = value
            with self.subTest(field=field), self.assertRaisesRegex(ValueError, "component evidence"):
                runner.check_result(self.case, result)

    def test_wrong_parameters_or_partial_point_validation_fail(self):
        self.result["parameters"]["rate"] = 9000
        with self.assertRaisesRegex(ValueError, "parameter differs"):
            runner.check_result(self.case, self.result)
        self.result["parameters"]["rate"] = 10000
        self.result["validation"]["pointsChecked"] = 199
        with self.assertRaisesRegex(ValueError, "every unique"):
            runner.check_result(self.case, self.result)

    def test_no_reader_work_does_not_pass_concurrent_target(self):
        self.result["validation"]["concurrentReadChecks"] = 0
        self.result["validation"]["readers"][0]["concurrentReadChecks"] = 0
        with self.assertRaisesRegex(ValueError, "gate disagrees"):
            runner.check_result(self.case, self.result)

    def test_only_warmup_reads_or_late_final_completion_do_not_pass(self):
        self.result["validation"]["readers"][0]["heldViewsOverlappingWrites"] = 0
        with self.assertRaisesRegex(ValueError, "gate disagrees"):
            runner.check_result(self.case, self.result)
        self.result["validation"]["readers"][0]["heldViewsOverlappingWrites"] = 2
        self.result["updates"]["actualDrainMs"] = 201
        with self.assertRaisesRegex(ValueError, "gate disagrees"):
            runner.check_result(self.case, self.result)

    def test_boolean_or_negative_counter_not_accepted(self):
        for value in [False, -1, 0.5]:
            self.result["updates"]["rejected"] = value
            with self.subTest(value=value), self.assertRaisesRegex(ValueError, "nonnegative integer"):
                runner.check_result(self.case, self.result)

    def test_missing_latency_samples_or_unbalanced_windows_are_rejected(self):
        self.result["latency"]["scheduledToApplied"]["samples"] = 11999
        with self.assertRaisesRegex(ValueError, "all applied updates"):
            runner.check_result(self.case, self.result)
        self.result["latency"]["scheduledToApplied"]["samples"] = 12000
        self.result["windows"][0]["offered"] = 11999
        with self.assertRaisesRegex(ValueError, "Window totals"):
            runner.check_result(self.case, self.result)

    def test_manifests_keep_product_targets_separate_from_probe(self):
        root = Path(__file__).resolve().parents[2]
        product = json.loads((root / "tests/performance/central-capacity-targets.json").read_text())
        probe = json.loads((root / "tests/performance/realtime-sustained-matrix.json").read_text())
        self.assertFalse(product["systemAcceptance"])
        self.assertEqual(product["status"], "unverified")
        self.assertFalse(probe["systemAcceptance"])
        for profile in product["profiles"]:
            self.assertGreaterEqual(profile["U"], profile["N"])
            self.assertGreater(profile["Upeak"], profile["U"])
            self.assertGreaterEqual(profile["soakHours"], 72)
        for case in probe["cases"]:
            arguments = runner.options(case["args"])
            self.assertLessEqual(int(arguments["--duration-ms"]), 10000)
            self.assertGreaterEqual(int(arguments["--readers"]), 1)


if __name__ == "__main__":
    unittest.main()
