"""Acceptance contract regressions; never starts a database, browser or listener."""

# Explicit test support paths; no production import depends on these modules.
import sys
from pathlib import Path
_test_root = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(_test_root / "tests/support"))
sys.path.insert(0, str(_test_root / "tests/acceptance"))
import importlib.util
import argparse
import json
from pathlib import Path
import tempfile
from types import SimpleNamespace
import unittest
import sys
from unittest.mock import patch

spec = importlib.util.spec_from_file_location("unified_deployment_runner", Path(__file__).with_name("run_unified_deployment.py"))
runner = importlib.util.module_from_spec(spec)
spec.loader.exec_module(runner)


class UnifiedDeploymentContractTests(unittest.TestCase):
    def test_exact_registered_schema46_inventory(self):
        tables, inputs = runner.migration_inventory()
        self.assertEqual(runner.SCHEMA_VERSION, 46)
        self.assertTrue(any(path.endswith("0046_logical_point_state_semantics.sql") for path in inputs))
        self.assertEqual(len(tables), 81)
        self.assertEqual(len(set(tables)), 81)
        for table in ("project_scope_graphs", "project_calculation_configs", "project_publication_batch_nodes",
                      "observation_mono_heads", "history_retention_tasks", "history_retention_commands"):
            self.assertIn(table, tables)
        self.assertTrue(any(path.endswith("0045_16_history_retention_commands.sql") for path in inputs))
        self.assertTrue(all(len(digest) == 64 for digest in inputs.values()))

    def test_matrix_has_all_distinct_required_business_cases(self):
        names = [row[0] for row in runner.LOOP_CASES]
        self.assertEqual(len(names), len(set(names)))
        self.assertEqual(set(runner.REQUIRED_CASES), {
            "four-role-installation", "scope-lease", "auxiliary-scope", "central-baseline", "template-lifecycle",
            "center-calculation", "observation-mono", "history-realtime", "history-events", "control-manual",
            "control-automatic", "control-release", "fire-monitoring", "specialized-monitoring"})
        self.assertEqual(len(runner.REQUIRED_CASES), len(set(runner.REQUIRED_CASES)))

    def test_each_control_mode_is_an_independent_command(self):
        args = SimpleNamespace(build_dir=Path("/test/build"), browser="/test/chrome")
        commands = {case[0]: [str(value) for value in runner.case_command(case, args)] for case in runner.LOOP_CASES}
        flags = {"--protocol-scenes", "--protocol-automatic", "--protocol-release"}
        for name, flag in (("control-manual", "--protocol-scenes"), ("control-automatic", "--protocol-automatic"), ("control-release", "--protocol-release")):
            self.assertEqual(set(commands[name]) & flags, {flag})
            self.assertTrue(commands[name][1].endswith("run_control_loop.py"))
        self.assertNotIn("--forwarding", commands["history-realtime"])
        self.assertIn("--forwarding", commands["history-events"])
        self.assertNotIn("--reconcile", commands["center-calculation"])
        self.assertNotIn("--equipment-scope", commands["template-lifecycle"])
        for name in ("template-lifecycle", "center-calculation", "observation-mono", "history-realtime", "history-events"):
            self.assertIn("--package-capture", commands[name])

    def test_installed_programs_are_explicit_and_missing_program_never_falls_back(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            (root / "bin").mkdir()
            for name in ("powercomm-scada-launch", "powercomm-launch", "powercommscada-migrate-mysql",
                         "powercommscada-package-capture", "powercommscada-server", "powercomm-forwarderd"):
                path = root / "bin" / name
                path.write_text("#!/bin/sh\nexit 0\n")
                path.chmod(0o700)
            acceptance = object.__new__(runner.Acceptance)
            acceptance.args = SimpleNamespace(browser="/test/chrome")
            acceptance.clean_env = {"PATH": "/usr/bin", "LD_LIBRARY_PATH": "/unrelated/library"}
            acceptance.installations = {"auxiliary-combined": ({}, root)}
            env, programs = acceptance.installed_environment()
            for name in ("SCADA", "FORWARD", "MIGRATE", "CAPTURE"):
                self.assertTrue(env["POWERCOMM_TEST_" + name + "_EXECUTABLE"].startswith(str(root / "bin")))
                self.assertEqual(programs[name.lower()]["sha256"], runner.sha256_file(env["POWERCOMM_TEST_" + name + "_EXECUTABLE"]))
            self.assertNotIn("LD_LIBRARY_PATH", env)
            (root / "bin/powercommscada-package-capture").unlink()
            with self.assertRaisesRegex(RuntimeError, "CAPTURE executable is missing"):
                acceptance.installed_environment()

    def test_incomplete_or_wrong_control_evidence_is_rejected(self):
        evidence = {"mode": "protocol-scenes", "wire": [{}] * 10, "restartNoReplay": True,
                    "permissives": ["remote", "maintenance", "fault"], "refreshPaused": True}
        runner.Acceptance.validate_loop_evidence("control-manual", evidence)
        for changed in ({**evidence, "wire": [{}] * 9}, {**evidence, "restartNoReplay": False},
                        {**evidence, "mode": "protocol-automatic"}, {**evidence, "permissives": ["remote"]}):
            with self.assertRaises(AssertionError):
                runner.Acceptance.validate_loop_evidence("control-manual", changed)
        with self.assertRaises(AssertionError):
            runner.Acceptance.validate_loop_evidence("center-calculation", {"complete": False})

    def test_skipped_pending_failed_or_missing_case_never_closes_acceptance(self):
        report = {"cases": {name: {"status": "passed"} for name in runner.REQUIRED_CASES}}
        self.assertTrue(runner.required_cases_passed(report))
        for status in ("skipped", "pending", "running", "failed"):
            report["cases"]["fire-monitoring"]["status"] = status
            self.assertFalse(runner.required_cases_passed(report))
        del report["cases"]["fire-monitoring"]
        self.assertFalse(runner.required_cases_passed(report))
        self.assertFalse(runner.required_cases_passed({"cases": {}}))

    def test_json_stdout_remains_exact_while_stderr_warning_is_retained(self):
        with tempfile.TemporaryDirectory() as temporary:
            acceptance = runner.Acceptance(SimpleNamespace(output_dir=Path(temporary) / "evidence", package="/test/package.tar.gz", skip_browser=False))
            try:
                output, code = acceptance.command("json-with-warning", [sys.executable, "-c",
                    'import json,sys; print(json.dumps({"sourceSchemaVersion":"45"})); print("driver reconnect warning", file=sys.stderr)'], capture_stdout=True)
                self.assertEqual(code, 0)
                self.assertEqual(json.loads(output), {"sourceSchemaVersion": "45"})
                check = acceptance.report["checks"][-1]
                self.assertIn("driver reconnect warning", (acceptance.output / check["log"]).read_text())
                self.assertEqual((acceptance.output / check["stdoutLog"]).read_text(), output)
            finally:
                acceptance.close()

    def test_cleanup_failure_or_incomplete_full_run_returns_nonzero(self):
        report = {"cases": {name: {"status": "passed"} for name in runner.REQUIRED_CASES},
                  "complete": True, "cleanupCompleted": True}
        self.assertEqual(runner.result_exit_code(report), 0)
        self.assertEqual(runner.result_exit_code({**report, "cleanupCompleted": False}), 1)
        self.assertEqual(runner.result_exit_code({**report, "complete": False}), 1)
        partial = {"cases": {"four-role-installation": {"status": "passed"}}, "selectedCases": ["four-role-installation"],
                   "complete": False, "cleanupCompleted": True}
        self.assertEqual(runner.result_exit_code(partial, partial=True), 0)
        self.assertEqual(runner.result_exit_code({**partial, "cleanupCompleted": False}, partial=True), 1)
        self.assertEqual(runner.result_exit_code({**partial, "cases": {}}, partial=True), 1)

    def test_explicit_selection_is_known_unique_and_always_bootstraps_four_roles(self):
        self.assertEqual(runner.parse_cases("fire-monitoring"), ("four-role-installation", "fire-monitoring"))
        self.assertEqual(runner.parse_cases("control-release,control-manual"),
                         ("four-role-installation", "control-manual", "control-release"))
        self.assertEqual(runner.parse_cases(",".join(runner.REQUIRED_CASES)), runner.REQUIRED_CASES)
        for invalid in ("", "unknown", "fire-monitoring,", ",fire-monitoring", "fire-monitoring,fire-monitoring", " fire-monitoring"):
            with self.assertRaises(argparse.ArgumentTypeError):
                runner.parse_cases(invalid)

    def test_partial_execution_never_marks_unselected_cases_or_whole_plan_passed(self):
        with tempfile.TemporaryDirectory() as temporary:
            acceptance = runner.Acceptance(SimpleNamespace(output_dir=Path(temporary) / "evidence", package="/test/package.tar.gz",
                skip_browser=False, cases=runner.parse_cases("fire-monitoring")))
            try:
                report = acceptance.report
                self.assertEqual(report["selectedCases"], ["four-role-installation", "fire-monitoring"])
                self.assertTrue(report["partialRun"])
                self.assertEqual(report["cases"]["scope-lease"]["status"], "not_selected")
                report["cases"]["four-role-installation"]["status"] = "passed"
                self.assertFalse(runner.selected_cases_passed(report))
                report["cases"]["fire-monitoring"]["status"] = "passed"
                self.assertTrue(runner.selected_cases_passed(report))
            finally:
                acceptance.close()
            self.assertFalse(acceptance.report["complete"])
            self.assertFalse(acceptance.report["passed"])
            self.assertEqual(runner.result_exit_code(acceptance.report, partial=True), 0)
            self.assertEqual(runner.result_exit_code(acceptance.report), 1)

    def test_bootstrap_only_selection_never_enters_business_or_browser_runners(self):
        with tempfile.TemporaryDirectory() as temporary:
            acceptance = runner.Acceptance(SimpleNamespace(output_dir=Path(temporary) / "evidence", package="/test/package.tar.gz",
                skip_browser=False, cases=runner.parse_cases("four-role-installation"), browser="/missing/browser", build_dir=Path("/missing/build")))
            try:
                with patch.object(acceptance, "installed_environment", side_effect=AssertionError("unselected program was accessed")), \
                     patch.object(acceptance, "monitoring", side_effect=AssertionError("unselected monitoring was executed")):
                    acceptance.browser()
                self.assertEqual(acceptance.report["checks"], [])
            finally:
                acceptance.close()

    def test_disposable_cleanup_receipt_requires_stopped_mysql_and_deleted_secrets(self):
        sys.path.insert(0, str(Path(__file__).parent))
        import run_minimal_loop
        with tempfile.TemporaryDirectory() as temporary:
            directory = Path(temporary)
            live = directory / "live"
            live.mkdir()
            (live / "test-secret").write_text("private disposable fixture")
            receipt = directory / "live-cleanup.json"
            self.assertFalse(run_minimal_loop.cleanup_disposable_runtime(live, SimpleNamespace(poll=lambda: None, pid=123), receipt))
            self.assertTrue((live / "test-secret").exists())
            self.assertEqual(json.loads(receipt.read_text()), {"schemaVersion": 1, "mysqlStopped": False,
                "ephemeralDataAndSecretsDeleted": False, "cleanupCompleted": False})
            stopped_receipt = directory / "stopped-cleanup.json"
            self.assertTrue(run_minimal_loop.cleanup_disposable_runtime(live, SimpleNamespace(poll=lambda: 0), stopped_receipt))
            self.assertFalse(live.exists())
            self.assertTrue(json.loads(stopped_receipt.read_text())["cleanupCompleted"])
            self.assertEqual(stopped_receipt.stat().st_mode & 0o777, 0o600)

    def test_midrun_tool_binary_or_package_drift_is_reported_exactly(self):
        with tempfile.TemporaryDirectory() as temporary:
            directory = Path(temporary)
            source, binary, package = [directory / name for name in ("tool.py", "fixture", "package.tar.gz")]
            for path in (source, binary, package):
                path.write_text("frozen input")
            report = {"acceptanceInputsSha256": {"tool.py": runner.sha256_file(source)},
                      "acceptanceBinariesSha256": {str(binary): runner.sha256_file(binary)},
                      "package": str(package), "packageSha256": runner.sha256_file(package)}
            with patch.object(runner, "ROOT", directory):
                self.assertEqual(runner.fingerprint_drift(report), [])
                source.write_text("changed harness")
                binary.unlink()
                package.write_text("changed package")
                self.assertEqual({item["path"] for item in runner.fingerprint_drift(report)}, {str(source), str(binary), str(package)})

    def test_demo_cleanup_requires_all_explicit_stopped_proofs(self):
        sys.path.insert(0, str(Path(__file__).parent))
        import run_auxiliary_demo
        with tempfile.TemporaryDirectory() as temporary:
            directory = Path(temporary)
            self.assertFalse(run_auxiliary_demo.completed_cleanup(directory))
            complete = {"schemaVersion": 1, "cleanupCompleted": True, "ownedChildProcessesStopped": True,
                        "mysqlStopped": True, "remainingProcessIds": []}
            for changed in ({**complete, "mysqlStopped": False}, {**complete, "ownedChildProcessesStopped": False},
                            {**complete, "remainingProcessIds": [123]}, {**complete, "cleanupCompleted": False}):
                (directory / "cleanup.json").write_text(json.dumps(changed))
                self.assertFalse(run_auxiliary_demo.completed_cleanup(directory))
            (directory / "cleanup.json").write_text(json.dumps(complete))
            self.assertTrue(run_auxiliary_demo.completed_cleanup(directory))


if __name__ == "__main__":
    unittest.main()
