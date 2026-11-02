#!/usr/bin/env python3
"""Runner lifecycle failures are mocked; no MySQL process or socket is started."""

# Explicit test support paths; no production import depends on these modules.
import sys
from pathlib import Path
_test_root = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(_test_root / "tests/support"))
sys.path.insert(0, str(_test_root / "tests/acceptance"))
import argparse
import contextlib
import io
import json
from pathlib import Path
import subprocess
import tempfile
import unittest
from unittest import mock

import run_capacity_mysql as runner


class CapacityMySqlRunnerTest(unittest.TestCase):
    def test_signal_denied_preserves_primary_error_and_running_directory(self):
        with tempfile.TemporaryDirectory(prefix="capacity-runner-test-") as directory:
            base = Path(directory)
            root = base / "private-mysql"
            root.mkdir()
            binary = base / "benchmark"
            binary.write_text("mock benchmark; never executed")
            binary.chmod(0o700)
            output = base / "result.json"
            server = mock.Mock(pid=12345)
            server.poll.return_value = None
            server.terminate.side_effect = PermissionError("signal denied by fixture")
            reservation = mock.MagicMock()
            reservation.__enter__.return_value.getsockname.return_value = ("127.0.0.1", 54321)
            settings = "8.0.46\tx86_64\tLinux\tREPEATABLE-READ\t1\t1\t134217728\t1\t16384\t67108864\tutf8mb4\tutf8mb4_0900_ai_ci\n"

            def command(arguments, **kwargs):
                if arguments[-1] == "SHUTDOWN":
                    return subprocess.CompletedProcess(arguments, 1, stderr="shutdown denied by fixture")
                return subprocess.CompletedProcess(arguments, 0)

            args = argparse.Namespace(binary=str(binary), output=str(output), label="test",
                samples_per_case=1024, repetitions=1, timeout=10, mysqld="mysqld", mysql="mysql")
            with mock.patch.object(runner.tempfile, "mkdtemp", return_value=str(root)), \
                    mock.patch.object(runner.platform, "platform", return_value="fixture Linux"), \
                    mock.patch.object(runner.shutil, "which", return_value="mock-tool"), \
                    mock.patch.object(runner.shutil, "copy2", side_effect=PermissionError("primary launch denied")), \
                    mock.patch.object(runner.shutil, "rmtree") as remove, \
                    mock.patch.object(runner.socket, "socket", return_value=reservation), \
                    mock.patch.object(runner.subprocess, "check_output", side_effect=["mysqld Ver 8.0.46", settings]), \
                    mock.patch.object(runner.subprocess, "Popen", return_value=server), \
                    mock.patch.object(runner.subprocess, "run", side_effect=command), \
                    contextlib.redirect_stdout(io.StringIO()):
                with self.assertRaisesRegex(PermissionError, "primary launch denied"):
                    runner.run(args)
                remove.assert_not_called()
            report = json.loads(output.read_text())
            self.assertEqual(report["primaryError"], {"type": "PermissionError", "message": "primary launch denied"})
            self.assertEqual(report["error"], "primary launch denied")
            self.assertEqual(report["shutdownExitCode"], 1)
            self.assertFalse(report["cleanupCompleted"])
            self.assertFalse(report["instanceStopped"])
            self.assertEqual(report["preservedTemporaryDirectory"], str(root))
            self.assertEqual(report["preservedServerPid"], 12345)
            self.assertEqual([error["stage"] for error in report["cleanupErrors"]], ["sqlShutdown", "terminate"])
            self.assertTrue(root.is_dir())
            server.kill.assert_not_called()
            server.wait.assert_not_called()

    def test_normal_sql_shutdown_waits_then_removes_directory_and_saves_report(self):
        with tempfile.TemporaryDirectory(prefix="capacity-runner-test-") as directory:
            root = Path(directory) / "private-mysql"
            root.mkdir()
            (root / "data").write_text("fixture data")
            output = Path(directory) / "result.json"
            server = mock.Mock(pid=12345)
            state = {"returncode": None}
            server.poll.side_effect = lambda: state["returncode"]

            def wait(timeout):
                state["returncode"] = 0
                return 0

            server.wait.side_effect = wait
            report = {"complete": True}
            with mock.patch.object(runner.subprocess, "run", return_value=subprocess.CompletedProcess([], 0)) as shutdown:
                self.assertTrue(runner._finalize_instance(server, ["mysql"], root, output, report))
            shutdown.assert_called_once()
            self.assertEqual(shutdown.call_args.args[0], ["mysql", "-e", "SHUTDOWN"])
            server.wait.assert_called_once_with(timeout=90)
            server.terminate.assert_not_called()
            server.kill.assert_not_called()
            self.assertFalse(root.exists())
            saved = json.loads(output.read_text())
            self.assertTrue(saved["cleanupCompleted"])
            self.assertTrue(saved["instanceStopped"])
            self.assertTrue(saved["temporaryDirectoryRemoved"])
            self.assertEqual(saved["shutdownExitCode"], 0)
            self.assertEqual(saved["cleanupErrors"], [])

    def test_directory_removal_failure_still_saves_primary_error(self):
        with tempfile.TemporaryDirectory(prefix="capacity-runner-test-") as directory:
            root = Path(directory) / "private-mysql"
            root.mkdir()
            output = Path(directory) / "result.json"
            server = mock.Mock(pid=12345)
            server.poll.return_value = 0
            report = {"primaryError": {"type": "RuntimeError", "message": "original benchmark failure"}}
            with mock.patch.object(runner.shutil, "rmtree", side_effect=PermissionError("remove denied")), \
                    mock.patch.object(runner.subprocess, "run") as shutdown:
                self.assertTrue(runner._finalize_instance(server, ["mysql"], root, output, report))
            shutdown.assert_not_called()
            saved = json.loads(output.read_text())
            self.assertEqual(saved["primaryError"]["message"], "original benchmark failure")
            self.assertTrue(saved["instanceStopped"])
            self.assertFalse(saved["cleanupCompleted"])
            self.assertEqual(saved["cleanupErrors"][0]["stage"], "removeTemporaryDirectory")
            self.assertTrue(root.is_dir())

    def test_kill_denied_after_terminate_timeout_keeps_running_directory(self):
        with tempfile.TemporaryDirectory(prefix="capacity-runner-test-") as directory:
            root = Path(directory) / "private-mysql"
            root.mkdir()
            output = Path(directory) / "result.json"
            server = mock.Mock(pid=12345)
            server.poll.return_value = None
            server.wait.side_effect = subprocess.TimeoutExpired("fixture mysqld", 10)
            server.kill.side_effect = PermissionError("kill denied")
            report = {"primaryError": {"type": "RuntimeError", "message": "original benchmark failure"}}
            with mock.patch.object(runner.subprocess, "run", return_value=subprocess.CompletedProcess([], 1, stderr="shutdown failed")), \
                    mock.patch.object(runner.shutil, "rmtree") as remove:
                self.assertTrue(runner._finalize_instance(server, ["mysql"], root, output, report))
                remove.assert_not_called()
            saved = json.loads(output.read_text())
            self.assertEqual(saved["primaryError"]["message"], "original benchmark failure")
            self.assertFalse(saved["cleanupCompleted"])
            self.assertEqual([error["stage"] for error in saved["cleanupErrors"]], ["sqlShutdown", "terminateWait", "kill"])
            self.assertTrue(root.is_dir())

    def test_report_write_denied_does_not_replace_primary_exception(self):
        report = {"primaryError": {"type": "RuntimeError", "message": "original benchmark failure"}}
        stderr = io.StringIO()
        with mock.patch.object(runner.shutil, "rmtree"), \
                mock.patch.object(Path, "write_text", side_effect=PermissionError("report denied")), \
                contextlib.redirect_stderr(stderr):
            with self.assertRaisesRegex(RuntimeError, "original benchmark failure"):
                try:
                    raise RuntimeError("original benchmark failure")
                finally:
                    self.assertFalse(runner._finalize_instance(None, None, Path("unused"), Path("unused.json"), report))
        fallback = json.loads(stderr.getvalue())
        self.assertEqual(fallback["primaryError"]["message"], "original benchmark failure")
        self.assertEqual(fallback["reportWriteErrors"][0]["type"], "PermissionError")


if __name__ == "__main__":
    unittest.main()
