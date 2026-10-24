"""Entrypoint/selection regression; no product or database service is started."""
import argparse
import contextlib
import io
import os
from pathlib import Path
import tempfile
import unittest
import subprocess
from unittest.mock import Mock, patch

import installed_runtime as runtime
import run_auxiliary_demo as demo
import run_control_loop as control
import run_minimal_loop as minimal


class InstalledRuntimeTests(unittest.TestCase):
    def executable(self, path):
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text("#!/bin/sh\nexit 0\n")
        path.chmod(0o700)
        return path

    def package(self, root):
        root.mkdir(parents=True, exist_ok=True)
        (root / "lib").mkdir()
        (root / "plugins").mkdir()
        return {tool: self.executable(root / "bin" / name) for tool, name in {
            "scada": "powercomm-scada-launch", "forward": "powercomm-launch",
            "capture": "powercommscada-package-capture", "migrate": "powercommscada-migrate-mysql",
        }.items()}

    def overrides(self, paths):
        return {runtime.EXECUTABLE_OVERRIDES[tool]: str(path) for tool, path in paths.items()}

    def test_build_defaults_remain_unchanged(self):
        default = Path("/build/not-required-in-this-test")
        for tool in runtime.EXECUTABLE_OVERRIDES:
            self.assertEqual(runtime.resolve_product_executable(tool, default, {}), default)
            self.assertEqual(runtime.product_environment(tool, default, {"PATH": "/host/bin"}), {"PATH": "/host/bin"})

    def test_explicit_invalid_paths_never_fall_back(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            default = self.executable(root / "default")
            unavailable = root / "not-executable"
            unavailable.touch()
            for tool, variable in runtime.EXECUTABLE_OVERRIDES.items():
                for value in ("", "relative/tool", str(root / "missing"), str(root), str(unavailable)):
                    with self.subTest(tool=tool, value=value), self.assertRaises(RuntimeError):
                        runtime.resolve_product_executable(tool, default, {variable: value})

    def test_bundled_runtime_only_changes_product_child_environment(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            paths = self.package(root)
            host = {**self.overrides(paths), "LD_LIBRARY_PATH": "/host/lib", "QT_PLUGIN_PATH": "/host/plugins"}
            original = dict(host)
            runtime.validate_product_overrides(host)
            for tool in ("capture", "migrate"):
                product = runtime.product_environment(tool, paths[tool], host)
                self.assertEqual(product["LD_LIBRARY_PATH"], str(root / "lib"))
                self.assertEqual(product["QT_PLUGIN_PATH"], str(root / "plugins"))
            for tool in ("scada", "forward"):
                self.assertEqual(runtime.product_environment(tool, paths[tool], host), host)
            self.assertEqual(host, original)

    def test_installed_native_tool_requires_its_bundled_runtime(self):
        with tempfile.TemporaryDirectory() as temporary:
            paths = self.package(Path(temporary))
            (Path(temporary) / "plugins").rmdir()
            for tool in ("capture", "migrate"):
                with self.subTest(tool=tool), self.assertRaises(RuntimeError):
                    runtime.validate_product_overrides({runtime.EXECUTABLE_OVERRIDES[tool]: str(paths[tool])})

    def test_minimal_rejects_bad_override_before_starting_any_process(self):
        with patch.dict(os.environ, {"POWERCOMM_TEST_SCADA_EXECUTABLE": "/missing/package/launcher"}, clear=True), \
                patch.object(minimal.subprocess, "check_output") as output, \
                patch.object(minimal.subprocess, "run") as run, \
                patch.object(minimal.subprocess, "Popen") as popen:
            with self.assertRaisesRegex(RuntimeError, "POWERCOMM_TEST_SCADA_EXECUTABLE"):
                minimal.run(argparse.Namespace(build_dir="/unbuilt"))
            output.assert_not_called()
            run.assert_not_called()
            popen.assert_not_called()

    def test_private_fault_account_uses_native_rsa_without_password_in_arguments(self):
        password = "private-random-test-password"
        result = subprocess.CompletedProcess([], 0, stderr="")
        with patch.object(minimal.subprocess, "run", return_value=result) as run:
            minimal.warm_disposable_password_authentication("/host/mysql", 12345, "powercommscada_app", password)
        command = run.call_args.args[0]
        self.assertIn("--host=127.0.0.1", command)
        self.assertIn("--port=12345", command)
        self.assertIn("--ssl-mode=DISABLED", command)
        self.assertIn("--get-server-public-key", command)
        self.assertNotIn(password, " ".join(command))
        self.assertEqual(run.call_args.kwargs["env"]["MYSQL_PWD"], password)

    def test_private_authentication_failure_exposes_only_numeric_driver_code(self):
        result = subprocess.CompletedProcess([], 1, stderr="ERROR 2061 (HY000): sensitive diagnostic /private/path password-value")
        with patch.object(minimal.subprocess, "run", return_value=result):
            with self.assertRaises(RuntimeError) as error:
                minimal.warm_disposable_password_authentication("mysql", 12345, "powercommscada_app", "password-value")
        self.assertEqual(str(error.exception), "Disposable MySQL password authentication failed (nativeErrorCode=2061)")

    def test_installed_migration_uses_private_product_user_only_for_browser(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            paths = self.package(root / "package")
            build = root / "build"
            self.executable(build / "tests/integration/powercommscada_minimal_loop_fixture")
            self.executable(build / "tests/integration/powercommscada_integration_mysql_probe")
            child = Mock()
            child.poll.return_value = None
            child.wait.side_effect = lambda **_: setattr(child.poll, "return_value", 0)
            reservation = Mock()
            reservation.getsockname.return_value = ("127.0.0.1", 12345)
            calls = []

            def execute(command, **kwargs):
                if "env" in kwargs:
                    kwargs["env"] = dict(kwargs["env"])
                calls.append((command, kwargs))
                return subprocess.CompletedProcess(command, 0)

            stale_admin = {"POWERCOMMSCADA_TEST_ADMIN_MYSQL_SOCKET": "/unrelated/mysql.sock",
                           "POWERCOMMSCADA_TEST_ADMIN_MYSQL_USERNAME": "unrelated-admin",
                           "POWERCOMMSCADA_TEST_ADMIN_MYSQL_PASSWORD": "unrelated-password"}
            with patch.dict(os.environ, {**self.overrides(paths), **stale_admin}, clear=True), \
                    patch.object(minimal.shutil, "which", return_value="/host/tool"), \
                    patch.object(minimal.subprocess, "check_output", return_value="mysqld Ver 8.0.41"), \
                    patch.object(minimal.socket, "socket") as socket, \
                    patch.object(minimal.subprocess, "Popen", return_value=child) as popen, \
                    patch.object(minimal.subprocess, "run", side_effect=execute), \
                    contextlib.redirect_stdout(io.StringIO()):
                socket.return_value.__enter__.return_value = reservation
                minimal.run(argparse.Namespace(build_dir=build))
            self.assertNotIn("env", popen.call_args.kwargs)
            initialize = next(kwargs for command, kwargs in calls if "--initialize-insecure" in command)
            self.assertNotIn("env", initialize)
            probe = next(kwargs for command, kwargs in calls if str(command[0]).endswith("integration_mysql_probe"))
            self.assertEqual(probe["env"]["POWERCOMMSCADA_TEST_MYSQL_USERNAME"], "root")
            self.assertNotIn("POWERCOMMSCADA_TEST_MYSQL_PASSWORD", probe["env"])
            self.assertFalse(any(key.startswith("POWERCOMMSCADA_TEST_ADMIN_MYSQL_") for key in probe["env"]))
            browser_command, browser = next((command, kwargs) for command, kwargs in calls if command[0] == "node")
            env = browser["env"]
            self.assertEqual(env["POWERCOMMSCADA_TEST_MYSQL_DATABASE"], "powercommscada")
            self.assertEqual(env["POWERCOMMSCADA_TEST_MYSQL_USERNAME"], "powercommscada_app")
            password = env["POWERCOMMSCADA_TEST_MYSQL_PASSWORD"]
            self.assertGreaterEqual(len(password), 32)
            self.assertNotIn(password, " ".join(str(value) for value in browser_command))
            self.assertNotIn("LD_LIBRARY_PATH", env)
            private_socket = next(value.removeprefix("--socket=") for value in popen.call_args.args[0]
                                  if value.startswith("--socket="))
            self.assertEqual(env["POWERCOMMSCADA_TEST_ADMIN_MYSQL_SOCKET"], private_socket)
            self.assertEqual(env["POWERCOMMSCADA_TEST_ADMIN_MYSQL_USERNAME"], "root")
            self.assertEqual(env["POWERCOMMSCADA_TEST_ADMIN_MYSQL_PASSWORD"], "")
            creation = next(kwargs["input"] for _, kwargs in calls if "CREATE USER 'powercommscada_app'" in kwargs.get("input", ""))
            self.assertIn(password, creation)
            self.assertNotIn("SUPER", creation)
            self.assertNotIn("ON *.*", creation)

    def test_every_control_mode_receives_all_current_common_defaults(self):
        modes = ([], ["--protocol"], ["--protocol-feedback"], ["--protocol-scenes"],
                 ["--protocol-automatic"], ["--protocol-release"])
        common = vars(minimal.create_parser().parse_args(["--build-dir", "/build"]))
        for mode in modes:
            with self.subTest(mode=mode), patch.dict(os.environ, {}, clear=True), \
                    patch("sys.argv", ["run_control_loop.py", "--build-dir", "/build", *mode]), \
                    patch.object(minimal, "run") as run:
                control.main()
                args = run.call_args.args[0]
                self.assertTrue(set(common).issubset(vars(args)))
                self.assertFalse(args.observation_mono)
                self.assertFalse(args.history_governance)
                self.assertFalse(args.calculations)
                self.assertFalse(args.project_templates)
                self.assertTrue(args.control)
                self.assertTrue(args.only_browser)
                self.assertEqual(args.protocol, bool(mode))
                if "--protocol-automatic" in mode:
                    self.assertEqual(os.environ["POWERCOMMSCADA_CONTROL_PROTOCOL_AUTOMATIC"], "1")
                if "--protocol-release" in mode:
                    self.assertEqual(os.environ["POWERCOMMSCADA_CONTROL_PROTOCOL_RELEASE"], "1")

    def test_conflicting_control_modes_fail_before_common_runner(self):
        modes = (["--protocol-automatic", "--protocol-release"],
                 ["--protocol-scenes", "--protocol-feedback"])
        for mode in modes:
            with self.subTest(mode=mode), patch.dict(os.environ, {}, clear=True), \
                    patch("sys.argv", ["run_control_loop.py", "--build-dir", "/build", *mode]), \
                    patch.object(minimal, "run") as run, contextlib.redirect_stderr(io.StringIO()):
                with self.assertRaises(SystemExit) as error:
                    control.main()
                self.assertEqual(error.exception.code, 2)
                run.assert_not_called()

    def test_analog_calculation_capture_requires_its_own_business_evidence(self):
        args = minimal.create_parser().parse_args(["--build-dir", "/build", "--calculations", "--forwarding"])
        env = {"POWERCOMMSCADA_LOOP_EVENTS": "1"}
        required = minimal.required_capture_participants(args, env)
        calculation_evidence = {"history.samples", "history.calculatedSamples",
                                "project.calculationConfiguration", "project.calculationOperations",
                                "project.forwardingConfiguration", "project.forwardingOperations",
                                "project.nodeRuntimeArtifacts", "project.publicationTasks",
                                "project.publicationBatches", "project.publicationBatchNodes",
                                "project.publicationBatchOperations", "equipment.directory", "equipment.operations",
                                "alarm.rules", "alarm.runtimeStates", "alarm.transitions"}
        self.assertTrue(calculation_evidence.issubset(required))
        counts = {participant: 1 for participant in required}
        # The real analog-only scene has no SOE input or event-history rows,
        # although its shared fixture advertises the event transport.
        counts.update({"history.eventSamples": 0, "event.inputs": 0})
        minimal.validate_populated_capture(counts, args, env)
        for participant in calculation_evidence:
            with self.subTest(participant=participant), self.assertRaises(RuntimeError) as error:
                minimal.validate_populated_capture({**counts, participant: 0}, args, env)
            self.assertIn(participant, str(error.exception))

    def test_real_event_history_capture_still_rejects_empty_soe_participants(self):
        args = minimal.create_parser().parse_args(["--build-dir", "/build", "--forwarding", "--history-governance"])
        env = {"POWERCOMMSCADA_LOOP_EVENTS": "1"}
        required = minimal.required_capture_participants(args, env)
        self.assertTrue({"history.eventSamples", "event.inputs", "event.inputStreamCheckpoints",
                         "project.forwardingConfiguration", "history.retention", "history.retentionTasks"}.issubset(required))
        counts = {participant: 1 for participant in required}
        counts["history.samples"] = 0
        minimal.validate_populated_capture(counts, args, env)
        for participant in ("history.eventSamples", "event.inputs", "event.inputStreamCheckpoints"):
            with self.subTest(participant=participant), self.assertRaises(RuntimeError):
                minimal.validate_populated_capture({**counts, participant: 0}, args, env)

    def test_realtime_history_capture_requires_nonempty_realtime_and_task_records(self):
        args = minimal.create_parser().parse_args(["--build-dir", "/build", "--history-governance"])
        required = minimal.required_capture_participants(args, {})
        self.assertTrue({"history.samples", "history.retention", "history.retentionTasks"}.issubset(required))
        counts = {participant: 1 for participant in required}
        counts.update({"history.eventSamples": 0, "event.inputs": 0})
        minimal.validate_populated_capture(counts, args, {})
        with self.assertRaises(RuntimeError):
            minimal.validate_populated_capture({**counts, "history.samples": 0}, args, {})

    def test_mono_capture_uses_observation_boundaries_not_legacy_event_checkpoints(self):
        args = minimal.create_parser().parse_args(["--build-dir", "/build", "--observation-mono"])
        required = minimal.required_capture_participants(args, {})
        mono_evidence = {"history.samples", "alarm.rules", "alarm.runtimeStates", "alarm.transitions",
                         "alarm.observationMonoHeads", "alarm.observationMonoBoundaries",
                         "alarm.recoveryAnchors", "alarm.recoveryObservationBoundaries",
                         "alarm.recoveryObservationStreams", "alarm.recoveryObservations",
                         "alarm.recoveryObservationOperations", "alarm.recoveryObservationInstallations"}
        self.assertTrue(mono_evidence.issubset(required))
        counts = {participant: 1 for participant in required}
        counts.update({"history.eventSamples": 0, "event.inputs": 0, "alarm.recoveryCheckpoints": 0})
        minimal.validate_populated_capture(counts, args, {})
        for participant in mono_evidence:
            with self.subTest(participant=participant), self.assertRaises(RuntimeError):
                minimal.validate_populated_capture({**counts, participant: 0}, args, {})

    def test_demo_can_use_package_without_build_product_programs(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            paths = self.package(root / "package")
            build = root / "build"
            simulator = self.executable(build / "tests/integration/powercommscada_auxiliary_demo_simulator")
            with patch.dict(os.environ, self.overrides(paths), clear=True):
                selected = demo.runtime_paths(build)
            self.assertEqual(selected, {"simulator": simulator, "server": paths["scada"],
                                        "forward": paths["forward"], "migrate": paths["migrate"]})

    def test_demo_supervisor_preserves_explicit_program_selections(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            package = root / "package"
            package.mkdir()
            overrides = self.overrides(self.package(package))
            state = root / "state"
            state.mkdir()
            (state / "ready.json").write_text("{}")
            child = Mock()
            child.poll.return_value = None
            with patch.dict(os.environ, overrides, clear=True), \
                    patch("sys.argv", ["run_auxiliary_demo.py", "start", "--state-dir", str(state)]), \
                    patch.object(demo, "live", side_effect=[False, True]), \
                    patch.object(demo.subprocess, "Popen", return_value=child) as popen, \
                    contextlib.redirect_stdout(io.StringIO()):
                demo.main()
            self.assertEqual(popen.call_args.kwargs["env"], overrides)
            self.assertNotIn("LD_LIBRARY_PATH", popen.call_args.kwargs["env"])


if __name__ == "__main__":
    unittest.main()
