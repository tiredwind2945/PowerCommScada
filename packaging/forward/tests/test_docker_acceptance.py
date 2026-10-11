import argparse
import contextlib
import io
import json
import os
from pathlib import Path
import signal
import subprocess
import sys
import tempfile
import time
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "tests/forward"))
from docker_acceptance import AcceptanceCancelled, Transcript, clean_owned_containers, completion, run, stream_process

SUMMARY = b"Totals: 3 passed, 0 failed, 0 skipped, 0 blacklisted\n"
MMS_REPORT_PATH = b"QINFO  : Iec61850Acceptance::reportsToIec104AndRevisionLifecycle() IEC61850_ACCEPTANCE reports->IEC104: value, quality, source timestamp, explicit Read semantics, persisted resource restart and rollback\n"
MMS_SERVER_PATH = b"QINFO  : Iec61850Acceptance::iec104ToServerMmsReadAndDurableRecovery() IEC61850_ACCEPTANCE IEC104->Server: real MMS read value/q/t, durable queued output crash replay; completion is LocalModelUpdated, not targetCommitted\n"
MMS_SUMMARY = b"Totals: 4 passed, 0 failed, 0 skipped, 0 blacklisted, 3335ms\n"


class DockerAcceptanceTests(unittest.TestCase):
    def test_stream_keeps_bounded_tail_disk_and_incremental_sample_evidence(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            transcript = Transcript(root / "run.log", root / "samples.jsonl", log_limit=512,
                                    sample_limit=4096, tail_limit=128)
            transcript.feed(b"x" * 200000 + b"\n")
            sample = b'SOAK_SAMPLE {"completedRounds":1}\n'
            for block in (sample[:10], sample[10:20], sample[20:]):
                transcript.feed(block)
            self.assertEqual(json.loads((root / "samples.jsonl").read_text()), {"completedRounds": 1})
            transcript.feed(b'ACCEPTANCE {"continuousSeconds":1}\n' + SUMMARY)
            transcript.close()
            self.assertLessEqual(len(transcript.tail), 128)
            self.assertLessEqual(len(transcript.pending), 65536)
            self.assertEqual((root / "run.log").stat().st_size, 512)
            self.assertTrue(transcript.truncated)
            self.assertTrue(completion(transcript, 0, "iec104", 0)[0])

    def test_cancellation_after_sample_write_cannot_replay_consumed_line(self):
        for complete_line in (True, False):
            with self.subTest(complete_line=complete_line), tempfile.TemporaryDirectory() as directory:
                root = Path(directory)
                transcript = Transcript(root / "run.log", root / "samples.jsonl")
                parse = transcript._line
                def cancel_after_write(line):
                    parse(line)
                    raise AcceptanceCancelled("SIGTERM")
                data = b'SOAK_SAMPLE {"round":1}' + (b"\n" if complete_line else b"")
                with patch.object(transcript, "_line", side_effect=cancel_after_write):
                    with self.assertRaises(AcceptanceCancelled):
                        transcript.feed(data)
                        transcript.finish()
                transcript.close()
                self.assertEqual(transcript.sample_count, 1)
                self.assertEqual(json.loads((root / "samples.jsonl").read_text()), {"round": 1})

    def test_actual_child_timeout_keeps_sample_and_reaps_child(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            transcript = Transcript(root / "run.log", root / "samples.jsonl")
            script = "import os,time; print(os.getpid(),flush=True); print('SOAK_SAMPLE {\"round\":1}',flush=True); time.sleep(5)"
            with self.assertRaises(subprocess.TimeoutExpired):
                stream_process([sys.executable, "-u", "-c", script], .3, transcript)
            transcript.close()
            pid = int((root / "run.log").read_text().splitlines()[0])
            with self.assertRaises(ProcessLookupError):
                os.kill(pid, 0)
            self.assertEqual(json.loads((root / "samples.jsonl").read_text()), {"round": 1})

    def test_eof_and_sample_limit_are_checked(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            transcript = Transcript(root / "run.log", root / "samples.jsonl", sample_limit=1)
            script = "import sys; sys.stdout.write('SOAK_SAMPLE {\"round\":1}\\nACCEPTANCE {}\\nTotals: 3 passed, 0 failed, 0 skipped, 0 blacklisted')"
            self.assertEqual(stream_process([sys.executable, "-c", script], 5, transcript), 0)
            transcript.close()
            self.assertTrue(transcript.zero_summary)
            self.assertFalse(completion(transcript, 0, "iec104", 0)[0])
            self.assertTrue(transcript.parse_errors)
            self.assertLessEqual((root / "samples.jsonl").stat().st_size, 1)

    def test_completed_168_hours_requires_verified_bounded_continuity(self):
        with tempfile.TemporaryDirectory() as directory:
            transcript = Transcript(Path(directory) / "run.log")
            transcript.metrics = {"continuousSeconds": 604801, "requestedDurationSeconds": 604800,
                                  "continuityVerified": True, "maximumVerificationGapMs": 4010,
                                  "verificationGapLimitMs": 31000}
            transcript.zero_summary = True
            self.assertEqual(completion(transcript, 0, "iec104", 604800), (True, True))
            for key, value in (("continuityVerified", False), ("continuityVerified", 1),
                               ("maximumVerificationGapMs", 604800000), ("continuousSeconds", float("inf")),
                               ("requestedDurationSeconds", 0)):
                original = transcript.metrics[key]; transcript.metrics[key] = value
                self.assertEqual(completion(transcript, 0, "iec104", 604800), (False, False))
                transcript.metrics[key] = original
            self.assertEqual(completion(transcript, 1, "iec104", 604800), (False, False))
            self.assertEqual(completion(transcript, 0, "iec61850", 0), (False, False))
            transcript.close()

    def test_actual_mms_output_requires_both_paths_clean_summary_and_successful_exit(self):
        complete = MMS_REPORT_PATH + MMS_SERVER_PATH + MMS_SUMMARY
        cases = (("complete", complete, 0, True),
                 ("missing-report", MMS_SERVER_PATH + MMS_SUMMARY, 0, False),
                 ("missing-server", MMS_REPORT_PATH + MMS_SUMMARY, 0, False),
                 ("missing-summary", MMS_REPORT_PATH + MMS_SERVER_PATH, 0, False),
                 ("failed-exit", complete, 1, False),
                 ("failed-summary", complete.replace(b"0 failed", b"1 failed"), 0, False),
                 ("skipped-summary", complete.replace(b"0 skipped", b"1 skipped"), 0, False),
                 ("metrics-without-paths", b"ACCEPTANCE {}\n" + MMS_SUMMARY, 0, False))
        for label, output, code, expected in cases:
            with self.subTest(label=label), tempfile.TemporaryDirectory() as directory:
                transcript = Transcript(Path(directory) / "run.log")
                script = "import sys; sys.stdout.buffer.write(" + repr(output) + "); sys.exit(" + str(code) + ")"
                actual = stream_process([sys.executable, "-c", script], 5, transcript)
                transcript.close()
                self.assertEqual(completion(transcript, actual, "iec61850", 0), (expected, False))
                if expected:
                    self.assertIsNone(transcript.metrics)
                    self.assertEqual(transcript.mms_paths, {"reports->IEC104", "IEC104->Server"})
                    self.assertEqual(completion(transcript, actual, "iec104", 0), (False, False))

    def test_new_failed_run_replaces_old_success_and_cleans_only_owned_names(self):
        for failure in (subprocess.TimeoutExpired("test", 1), KeyboardInterrupt(), RuntimeError("probe failed")):
            with self.subTest(failure=type(failure).__name__), tempfile.TemporaryDirectory() as directory:
                root = Path(directory); output = root / "results"; output.mkdir()
                (output / "report.json").write_text('{"passed":true,"completed168Hours":true,"runId":"old"}')
                (root / "package").write_bytes(b"fixture")
                harness = root / "build/tests/forward/powercommforwarder_iec104_acceptance"
                harness.parent.mkdir(parents=True); harness.write_bytes(b"fixture")
                library = root / "libQt6Test.so.6"; library.write_bytes(b"fixture")
                args = argparse.Namespace(output=output, package=root / "package", build_dir=root / "build",
                    rounds=5, suite="iec104", duration_seconds=1, interval_ms=1000, sudo=False, image="fixture")
                calls = []
                def streamed(command, *_):
                    initial = json.loads((output / "report.json").read_text())
                    self.assertFalse(initial["passed"]); self.assertFalse(initial["completed168Hours"])
                    self.assertNotEqual(initial["runId"], "old")
                    self.assertEqual(command[-2 if command[-1] == "/acceptance/protocol-acceptance" else -3], "fixture-image")
                    self.assertNotIn("fixture", command)
                    calls.append(command)
                    if isinstance(failure, RuntimeError) or len(calls) == 2:
                        raise failure
                    return 0
                def checked(command, **_):
                    if "inspect" in command:
                        return b'[{"Id":"fixture-image","Architecture":"amd64"}]'
                    return f"libQt6Test.so.6 => {library} (0x0)"
                with patch("docker_acceptance.ROOT", root), patch("docker_acceptance.extract_package"), \
                     patch("docker_acceptance.verify_package", return_value={}), \
                     patch("docker_acceptance.subprocess.check_output", side_effect=checked), \
                     patch("docker_acceptance.stream_process", side_effect=streamed), \
                     patch("docker_acceptance.clean_owned_containers", return_value=[]) as cleanup, \
                     contextlib.redirect_stdout(io.StringIO()):
                    self.assertEqual(run(args), 1)
                result = json.loads((output / "report.json").read_text())
                self.assertFalse(result["passed"]); self.assertFalse(result["completed168Hours"])
                self.assertEqual(result["state"], "failed"); self.assertTrue(result["failure"])
                names = cleanup.call_args.args[1]
                self.assertEqual(len(names), len(calls))
                self.assertTrue(all(name.startswith("powercomm-acceptance-" + result["runId"]) for name in names))

    def test_actual_sigterm_reaps_stream_child_cleans_owned_names_and_replaces_success(self):
        for phase in ("probe", "test"):
            with self.subTest(phase=phase), tempfile.TemporaryDirectory() as directory:
                root = Path(directory); output = root / "results"; output.mkdir()
                (output / "report.json").write_text('{"passed":true,"completed168Hours":true,"runId":"old"}')
                (root / "package").write_bytes(b"fixture")
                harness = root / "build/tests/forward/powercommforwarder_iec104_acceptance"
                harness.parent.mkdir(parents=True); harness.write_bytes(b"fixture")
                (root / "libQt6Test.so.6").write_bytes(b"fixture")
                binaries = root / "bin"; binaries.mkdir()
                docker = binaries / "docker"
                docker.write_text("#!" + sys.executable + "\n" + '''import json, os, pathlib, sys, time
root=pathlib.Path(os.environ["ACCEPTANCE_FIXTURE"]); args=sys.argv[1:]
with (root/"commands.jsonl").open("a") as commands:
    commands.write(json.dumps(args)+"\\n")
if args[:2]==["image","inspect"]:
    print('[{"Id":"sha256:fixture-image","Architecture":"amd64"}]')
elif args[0]=="run":
    phase="probe" if "--runtime-probe" in args else "test"
    if phase==os.environ["ACCEPTANCE_PHASE"]:
        (root/"stream-child.pid").write_text(str(os.getpid()))
        print("READY "+str(os.getpid()),flush=True)
        if phase=="test": print('SOAK_SAMPLE {"round":1}',flush=True)
        time.sleep(60)
elif args[:2]!=["rm","--force"]:
    sys.exit(2)
''')
                docker.chmod(0o755)
                ldd = binaries / "ldd"
                ldd.write_text("#!" + sys.executable + "\nimport os\nprint('libQt6Test.so.6 => '+os.environ['ACCEPTANCE_FIXTURE']+'/libQt6Test.so.6 (0x0)')\n")
                ldd.chmod(0o755)
                driver = '''import pathlib, sys
sys.path.insert(0, sys.argv[1]); import docker_acceptance as runner
root=pathlib.Path(sys.argv[2]); runner.ROOT=root
runner.extract_package=lambda *args: None
runner.verify_package=lambda *args: {}
sys.argv=["docker_acceptance.py","--package",str(root/"package"),"--build-dir",str(root/"build"),"--output",str(root/"results"),"--image","mutable-fixture-tag"]
raise SystemExit(runner.main())
'''
                environment = {**os.environ, "PATH": str(binaries) + os.pathsep + os.environ.get("PATH", ""),
                               "ACCEPTANCE_FIXTURE": str(root), "ACCEPTANCE_PHASE": phase}
                process = subprocess.Popen([sys.executable, "-c", driver,
                    str(Path(__file__).resolve().parents[3] / "tests/forward"), str(root)],
                    stdout=subprocess.PIPE, stderr=subprocess.PIPE, env=environment)
                pid = None
                try:
                    log = output / ("runtime-probe.log" if phase == "probe" else "iec104.log")
                    deadline = time.monotonic() + 10
                    samples = output / "samples.jsonl"
                    def evidence_started():
                        ready = log.exists() and b"READY " in log.read_bytes()
                        return ready and (phase == "probe" or (samples.exists() and samples.read_bytes().endswith(b"\n")))
                    while time.monotonic() < deadline and process.poll() is None:
                        if evidence_started():
                            break
                        time.sleep(.01)
                    self.assertIsNone(process.poll())
                    self.assertTrue(evidence_started(), "Stream child did not publish its initial evidence")
                    pid = int((root / "stream-child.pid").read_text())
                    process.send_signal(signal.SIGTERM)
                    stdout, stderr = process.communicate(timeout=10)
                    self.assertEqual(process.returncode, 1, (stdout + stderr).decode())
                    with self.assertRaises(ProcessLookupError):
                        os.kill(pid, 0)
                    result = json.loads((output / "report.json").read_text())
                    self.assertEqual(result["state"], "failed")
                    self.assertFalse(result["passed"]); self.assertFalse(result["completed168Hours"])
                    self.assertNotEqual(result["runId"], "old")
                    self.assertIn("SIGTERM", result["failure"])
                    commands = [json.loads(line) for line in (root / "commands.jsonl").read_text().splitlines()]
                    runs = [command for command in commands if command[0] == "run"]
                    owned = [command[command.index("--name") + 1] for command in runs]
                    self.assertEqual([command[-1] for command in commands if command[:2] == ["rm", "--force"]], owned)
                    self.assertEqual(len(owned), 1 if phase == "probe" else 2)
                    self.assertTrue(all(name.startswith("powercomm-acceptance-" + result["runId"]) for name in owned))
                    self.assertTrue(all("sha256:fixture-image" in command and "mutable-fixture-tag" not in command for command in runs))
                    self.assertEqual(result["imageId"], "sha256:fixture-image")
                    if phase == "test":
                        self.assertEqual(json.loads((output / "samples.jsonl").read_text()), {"round": 1})
                finally:
                    if process.poll() is None:
                        process.kill()
                    process.communicate(timeout=5)
                    if pid is None and (root / "stream-child.pid").exists():
                        pid = int((root / "stream-child.pid").read_text())
                    if pid is not None:
                        try:
                            os.kill(pid, signal.SIGKILL)
                        except ProcessLookupError:
                            pass

    def test_cleanup_reports_real_failures_but_accepts_already_removed_owned_container(self):
        responses = [subprocess.CompletedProcess([], 1, b"Error: No such container: owned-a"),
                     subprocess.CompletedProcess([], 1, b"Docker daemon unavailable")]
        with patch("docker_acceptance.subprocess.run", side_effect=responses) as removed:
            errors = clean_owned_containers(["docker"], ["owned-a", "owned-b"])
        self.assertEqual(len(errors), 1); self.assertIn("owned-b", errors[0])
        self.assertEqual([call.args[0][-1] for call in removed.call_args_list], ["owned-a", "owned-b"])
