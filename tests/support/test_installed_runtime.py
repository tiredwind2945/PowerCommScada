"""Entrypoint/selection regression; no product or database service is started."""

# Explicit test support paths; no production import depends on these modules.
import sys
from pathlib import Path
_test_root = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(_test_root / "tests/support"))
sys.path.insert(0, str(_test_root / "tests/acceptance"))
sys.path.insert(0, str(_test_root / "tests/performance"))
import argparse
import contextlib
import io
import json
import os
from pathlib import Path
import tempfile
import unittest
import subprocess
import shutil
import signal
from unittest.mock import Mock, patch

import installed_runtime as runtime
import run_auxiliary_demo as demo
import run_control_loop as control
import run_minimal_loop as minimal
import summarize_auxiliary_recovery as recovery
import benchmark_mysql_recovery as mysql_benchmark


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

    def test_mixed_workload_rejects_overlapping_scenes_and_existing_evidence(self):
        with tempfile.TemporaryDirectory() as temporary:
            evidence = Path(temporary) / "evidence.json"
            evidence.write_text('{"complete":true}')
            cleanup_only = Path(temporary) / "cleanup-only.json"
            Path(str(cleanup_only) + ".runtime-cleanup.json").write_text('{"cleanupCompleted":true}')
            cases = [(["--calculations"], "separate isolated scenario"),
                     (["--observation-mono"], "separate isolated scenario"),
                     (["--partition-history"], "separate isolated scenario"),
                     (["--reference-workbooks", "/unused"], "separate isolated scenario"),
                     (["--collector"], "separate isolated scenario"),
                     (["--auxiliary-rtdb-points", "4096"], "separate isolated scenario"),
                     (["--auxiliary-mixed-evidence", str(evidence)], "already exists"),
                     (["--auxiliary-mixed-evidence", str(cleanup_only)], "already exists")]
            for flags, message in cases:
                with self.subTest(flags=flags), patch.object(minimal.subprocess, "Popen") as popen:
                    args = minimal.create_parser().parse_args(["--build-dir", "/unbuilt",
                        "--auxiliary-mixed", "qualified", *flags])
                    with self.assertRaisesRegex(RuntimeError, message):
                        minimal.run(args)
                    popen.assert_not_called()
            self.assertEqual(evidence.read_text(), '{"complete":true}')

    def test_mixed_environment_removes_other_scenes_without_losing_runtime_paths(self):
        kept = {"PATH": "/tools", "QT_PLUGIN_PATH": "/qt/plugins", "LD_LIBRARY_PATH": "/qt/lib",
                "POWERCOMM_TEST_FORWARD_EXECUTABLE": "/package/forward",
                "POWERCOMMSCADA_TEST_BROWSER": "/browser",
                "POWERCOMMSCADA_TEST_MYSQL_HOST": "127.0.0.1"}
        stale = {"POWERCOMMSCADA_LOOP_CALCULATIONS": "1", "POWERCOMMSCADA_LOOP_EVENTS": "1",
                 "POWERCOMMSCADA_LOOP_AUX_MODE": "qualified", "POWERCOMMSCADA_CONTROL_PROTOCOL": "1",
                 "POWERCOMMSCADA_CONTROL_SIMULATION": "1", "POWERCOMMSCADA_AUTOMATIC_TRIGGER": "alarm",
                 "POWERCOMMSCADA_SCOPE_COMMIT_FAULT": "after_commit",
                 "POWERCOMMSCADA_TEST_OFFLINE_REPLACEMENT": "1"}
        original = {**kept, **stale}
        self.assertEqual(minimal.mixed_environment(original), kept)
        self.assertEqual(original, {**kept, **stale})

    def test_mixed_result_rejects_false_success_wrong_mode_and_shortened_workload(self):
        targets = json.loads((Path(__file__).resolve().parents[1]
                              / "performance/auxiliary-mixed-targets.json").read_text())
        profile = targets["modes"]["qualified"]
        health = {"checks": [{"name": "calculated-alarms", "status": "ok", "detail": "rejected=0; failed=0"}]}
        raw = {"streamId": "original", "captureId": "capture", "monotonicEpoch": "clock"}
        active = {"configRevision": "published-1", "instanceId": "node", "sessionEpoch": "1"}
        backlog = {"streamId": raw["streamId"], "nextSequence": "1400000", "ackNextSequence": "400000",
                   "pendingSequenceSpan": "1000000", "rawNextSequence": "400010",
                   "offlineFrontier": "1228801", "offlineRemaining": "828791"}
        valid = {"schemaVersion": 1, "scope": "auxiliary-mixed-real-chain", "complete": True,
                 "windows": [{"phase": phase, "health": health} for phase in
                             ("online mixed steady load", "waiting for fresh recovery baseline", "live recovery")],
                 "beforeOutage": {"health": health, "point": {"streamId": "previous"}}, "finalHealth": health,
                 "mode": "qualified", "qualified": True, "targets": targets, "profile": profile,
                 "source": {"completed": "9040000"}, "rawConservation": {"count": "9040000"},
                 "initial": {"point": {"configRevision": "published-1"}, "raw": raw},
                 "liveRecoveryEnd": {"point": {**active, "streamId": "business", "availability": "current"}},
                 "readerSockets": [{"client": i, "renderStart": {"transport": {"sockets": [
                     {"id": 1, "activeRevisionId": "published-1", "references": list(range(32)),
                      "closedAt": None, "invalidFrames": 0, "resyncRequired": 0, "catalogId": 1,
                      "createdAt": 16000, "firstCurrentAt": 20000 + i, "firstCurrentStreamId": "display"}]}}} for i in range(2)],
                 "recoveryTiming": {"startedAt": "1970-01-01T00:00:00.000Z", "httpReadyMilliseconds": 4000, "firstCurrentMilliseconds": 15000,
                                    "firstCurrentStreamId": "display", "businessBoundaryObservedMilliseconds": 65000,
                                    "firstCurrentBacklog": {**backlog, "startedMilliseconds": 15001, "sampledMilliseconds": 15005},
                                    "bothCurrentBacklog": {**backlog, "startedMilliseconds": 20010, "sampledMilliseconds": 20011},
                                    "clients": [{"client": i, "points": 32, "socketId": 1,
                                                 "pointStreamId": "display", "businessStreamId": "business",
                                                 "activeRevisionId": "published-1", "currentMilliseconds": 20000 + i}
                                                for i in range(2)],
                                    "bothCurrentMilliseconds": 20001, "targetMilliseconds": 60000, "targetMet": True,
                                    "completedMilliseconds": profile["recoverySeconds"] * 1000},
                 "liveCatchup": {"actualCatchupMilliseconds": 250000, "offlinePrefixPersisted": True,
                                 "businessBoundary": {**raw, **active, "boundaryId": "boundary", "pointStreamId": "business",
                                                      "captureClosed": False, "rawPrefixPersisted": True, "checkpointCount": 32,
                                                      "nextSequence": "1500000", "receivedNextSequence": "1500001"},
                                 "sourceRunning": True, "pendingSequenceSpan": "1024", "steadySamples": 3,
                                 "pendingMaximum": 32768, "offlineFrontier": "1228801"},
                 "durations": {phase + "Milliseconds": profile[phase + "Seconds"] * 1000
                               for phase in ("online", "offline", "recovery")}}
        cleanup = {"schemaVersion": 1, "browserClosed": True, "fixtureStopped": True,
                   "fixtureExitedNormally": True, "fixtureFilesDeleted": True,
                   "interrupted": False, "cleanupCompleted": True}
        cases = [
            (lambda row: row.update(complete=False), "not complete"),
            (lambda row: row.update(failure={"message": "late failure"}), "not complete"),
            (lambda row: row.pop("finalHealth"), "calculated alarm health"),
            (lambda row: row["windows"].pop(1), "calculated alarm health"),
            (lambda row: row["beforeOutage"]["health"]["checks"][0].update(detail="rejected=1; failed=0"),
             "calculated alarm health"),
            (lambda row: row.pop("rawConservation"), "raw count"),
            (lambda row: row["rawConservation"].update(count="9039999"), "raw count"),
            (lambda row: row.pop("source"), "raw count"),
            (lambda row: row.update(mode="smoke"), "mode or qualification"),
            (lambda row: row.update(qualified=False), "mode or qualification"),
            (lambda row: row["profile"].update(offlineSeconds=15), "frozen workload"),
            (lambda row: row["targets"].update(sourcePoints=1000), "frozen workload"),
            (lambda row: row["targets"].update(sourceFrameSchedule="tick-prefix-v1"), "frozen workload"),
            (lambda row: row["targets"].update(sourceFramesPerCycle=48), "frozen workload"),
            (lambda row: row["targets"].update(sourceMaximumCatchupObservations=513), "frozen workload"),
            (lambda row: row["targets"]["sourceGroupFramesPerCycle"].update(analog=22), "frozen workload"),
            (lambda row: row["durations"].update(onlineMilliseconds=1799999), "online phase"),
            (lambda row: row["durations"].update(offlineMilliseconds=299999), "offline phase"),
            (lambda row: row["durations"].update(recoveryMilliseconds=600001), "time budget"),
            (lambda row: row["durations"].update(recoveryMilliseconds=float("nan")), "duration is invalid"),
            (lambda row: row["liveCatchup"].update(actualCatchupMilliseconds=600001), "time budget"),
            (lambda row: row["liveCatchup"].update(sourceRunning=False), "continuing source traffic"),
            (lambda row: row["liveCatchup"].update(offlinePrefixPersisted=False), "continuing source traffic"),
            (lambda row: row["liveCatchup"].update(steadySamples=2), "continuing source traffic"),
            (lambda row: row["liveCatchup"].update(pendingSequenceSpan="32769"), "live backlog"),
            (lambda row: row.pop("readerSockets"), "socket evidence"),
            (lambda row: row["readerSockets"][1]["renderStart"]["transport"]["sockets"][0].update(firstCurrentAt=33), "socket evidence"),
            (lambda row: row.pop("recoveryTiming"), "recovery timing"),
            (lambda row: row["recoveryTiming"]["clients"].pop(), "recovery clients"),
            (lambda row: row["recoveryTiming"]["clients"][1].update(points=31), "client snapshot"),
            (lambda row: row["recoveryTiming"]["clients"][0].update(activeRevisionId="old"), "client snapshot"),
            (lambda row: row["recoveryTiming"]["clients"][0].update(currentMilliseconds=100), "client snapshot"),
            (lambda row: row["recoveryTiming"].update(bothCurrentMilliseconds=20000), "dual-client recovery"),
            (lambda row: row["recoveryTiming"].update(targetMet=False), "dual-client recovery"),
            (lambda row: row["recoveryTiming"].update(firstCurrentStreamId="previous"), "fresh point streams"),
            (lambda row: row["recoveryTiming"].pop("firstCurrentBacklog"), "backlog evidence"),
            (lambda row: row["recoveryTiming"]["bothCurrentBacklog"].update(startedMilliseconds=15000), "backlog evidence"),
            (lambda row: row["recoveryTiming"]["bothCurrentBacklog"].update(offlineRemaining="0"), "backlog evidence"),
            (lambda row: row["recoveryTiming"]["firstCurrentBacklog"].update(pendingSequenceSpan="1"), "backlog evidence"),
            (lambda row: row["recoveryTiming"]["clients"][1].update(businessStreamId="display"), "browser handoff"),
            (lambda row: row["recoveryTiming"].update(businessBoundaryObservedMilliseconds=250001), "business boundary"),
            (lambda row: row["liveCatchup"].pop("businessBoundary"), "business boundary"),
            (lambda row: row["liveCatchup"]["businessBoundary"].update(nextSequence="1228800"), "business boundary"),
            (lambda row: row["liveCatchup"]["businessBoundary"].update(captureId="different"), "business boundary"),
            (lambda row: row["liveCatchup"]["businessBoundary"].update(checkpointCount=31), "business boundary"),
            (lambda row: row["liveCatchup"]["businessBoundary"].update(pointStreamId="display"), "business boundary"),
        ]
        with tempfile.TemporaryDirectory() as temporary:
            path = Path(temporary) / "mixed.json"
            receipt = Path(str(path) + ".runtime-cleanup.json")
            with self.assertRaisesRegex(RuntimeError, "readable result"):
                minimal.validate_auxiliary_mixed_evidence(path, "qualified", targets)
            receipt.write_text(json.dumps(cleanup))
            path.write_text(json.dumps(valid))
            self.assertEqual(minimal.validate_auxiliary_mixed_evidence(path, "qualified", targets), valid)
            for change, message in cases:
                with self.subTest(message=message):
                    row = json.loads(json.dumps(valid)); change(row); path.write_text(json.dumps(row))
                    with self.assertRaisesRegex(RuntimeError, message):
                        minimal.validate_auxiliary_mixed_evidence(path, "qualified", targets)
            path.write_text(json.dumps(valid))
            for field, value in (("fixtureStopped", False), ("fixtureFilesDeleted", False),
                                 ("fixtureExitedNormally", False), ("interrupted", True)):
                with self.subTest(cleanup=field):
                    receipt.write_text(json.dumps({**cleanup, field: value}))
                    with self.assertRaisesRegex(RuntimeError, "cleanup was not proven"):
                        minimal.validate_auxiliary_mixed_evidence(path, "qualified", targets)
            receipt.write_text(json.dumps(cleanup))
            smoke_profile = targets["modes"]["smoke"]
            smoke = {**valid, "mode": "smoke", "qualified": False, "profile": smoke_profile,
                     "recoveryTiming": {**valid["recoveryTiming"], "completedMilliseconds": 120000,
                                        "bothCurrentBacklog": {**backlog, "startedMilliseconds": 60010, "sampledMilliseconds": 60011},
                                        "clients": [valid["recoveryTiming"]["clients"][0],
                                                    {**valid["recoveryTiming"]["clients"][1], "currentMilliseconds": 60001}],
                                        "bothCurrentMilliseconds": 60001, "targetMet": False},
                     "liveCatchup": {**valid["liveCatchup"], "actualCatchupMilliseconds": 80000},
                     "durations": {phase + "Milliseconds": smoke_profile[phase + "Seconds"] * 1000
                                   for phase in ("online", "offline", "recovery")}}
            smoke["readerSockets"][1]["renderStart"]["transport"]["sockets"][0]["firstCurrentAt"] = 60001
            path.write_text(json.dumps(smoke))
            self.assertEqual(minimal.validate_auxiliary_mixed_evidence(path, "smoke", targets), smoke)
            smoke["qualified"] = True; path.write_text(json.dumps(smoke))
            with self.assertRaisesRegex(RuntimeError, "mode or qualification"):
                minimal.validate_auxiliary_mixed_evidence(path, "smoke", targets)
            overflow = {**smoke, "mode": "overflow", "qualified": False, "profile": targets["modes"]["overflow"],
                        "overflow": {"tail": {"kind": "gap", "reason": "capacityExceeded"}}}
            overflow.pop("liveCatchup")
            overflow["durations"] = {phase + "Milliseconds": targets["modes"]["overflow"][phase + "Seconds"] * 1000
                                     for phase in ("online", "offline", "recovery")}
            path.write_text(json.dumps(overflow))
            self.assertEqual(minimal.validate_auxiliary_mixed_evidence(path, "overflow", targets), overflow)
            overflow["overflow"]["tail"]["reason"] = "captureStarted"; path.write_text(json.dumps(overflow))
            with self.assertRaisesRegex(RuntimeError, "explicit durable capacity gap"):
                minimal.validate_auxiliary_mixed_evidence(path, "overflow", targets)

    def test_mixed_timing_summary_uses_full_logs_and_distinguishes_commit_and_ack(self):
        def sample(second, next_sequence, center, ack):
            stream = {"streamId": "stream-1", "nextSequence": str(next_sequence),
                      "ackNextSequence": str(ack)}
            return {"at": f"2026-12-26T01:00:{second:02}.000Z", "phase": "recovery",
                    "raw": {"streamId": "stream-1", "nextSequence": str(center)},
                    "mysql": {"Innodb_redo_log_current_lsn": "100000001000", "Innodb_redo_log_checkpoint_lsn": "100000000000",
                              "Innodb_buffer_pool_pages_flushed": str(second * 240)},
                    "runtime": {"source": {"completed": str(next_sequence)}, "scada": {}, "forward": {},
                                "observations": {"databases": [{"streams": [stream]}]}}}

        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "mixed.json"
            path.write_text(json.dumps({"scope": "auxiliary-mixed-real-chain", "mode": "smoke",
                "phase": "failed", "complete": False, "initial": {"raw": {"streamId": "stream-1"}},
                "recoveryTiming": {"startedAt": "2026-12-26T01:00:00.000Z"},
                "finishedAt": "2026-12-26T01:00:10.000Z",
                "windows": [sample(1, 1000, 100, 50), sample(6, 1100, 900, 500)]}))
            logs = Path(str(path) + ".diagnostics")
            logs.mkdir()
            stamp = "2026-12-26T09:00:05.010+08:00 "
            (logs / "scada.log").write_text(
                "2026-12-26T01:00:11.000Z RECOVERY_INBOX_TIMING records 10 commit_us 90000\n"
                + "".join(f"{stamp}RECOVERY_INBOX_TIMING records 10 commit_us {i}\n" for i in range(1, 101))
                + stamp + "RECOVERY_DISPATCH_SELECTED frames 2 records 10 wire_bytes 1234\n"
                + stamp + 'CALCULATION_HISTORY_TIMING {"acceptedRecords":16,"metadataMicros":123,"admissionOnly":true}\n'
                + stamp + "CALCULATED_ALARM_TIMING cache_hit 1 updates 16 wait_us 44\n"
                + stamp + "HISTORY_PRODUCER_RETIRE_TIMING records 16 commit_us 778\n"
                + stamp + "ALARM_PIPELINE_TIMING queue_jobs 2 wait_us 43\n"
                + stamp + "RECOVERY_CONNECTION_TIMING open_us 121\n"
                + stamp + "RECOVERY_INPUT_TIMING records 10 validate_us 302\n"
                + stamp + "RECOVERY_INBOX_TIMING insert_statements 3 max_execute_us 195\n"
                + stamp + 'POINT_SET_TIMING {"schemaVersion":1,"waitMillis":11,"sessionMicros":234,'
                          '"scopeMicros":43,"snapshotMicros":122,"enqueueMicros":1,"totalMicros":400,'
                          '"sessionQueueMicros":30,"sessionBackendMicros":200,"sessionDispatchMicros":4,'
                          '"unexpectedMicros":10000}\n')
            (logs / "forward.log").write_text(stamp + 'OBSERVATION_TRANSPORT_TIMING {"oldestAckMillis":51,"walCheckpointRuns":"7","walCheckpointFailures":"0"}\n')
            result = recovery.summarize(path)
            self.assertNotIn("pendingRejections", result["diagnostics"])
            phase = result["diagnostics"]["phases"]["recovery"]
            stats = phase["distributions"]
            self.assertEqual(stats["POINT_SET_TIMING.sessionMicros"]["maximum"], 234)
            self.assertEqual(stats["POINT_SET_TIMING.totalMicros"]["mean"], 400)
            self.assertEqual(stats["POINT_SET_TIMING.sessionQueueMicros"]["maximum"], 30)
            self.assertEqual(stats["POINT_SET_TIMING.sessionBackendMicros"]["maximum"], 200)
            self.assertEqual(stats["POINT_SET_TIMING.sessionDispatchMicros"]["maximum"], 4)
            self.assertEqual(stats["OBSERVATION_TRANSPORT_TIMING.walCheckpointRuns"]["maximum"], 7)
            self.assertEqual(stats["CALCULATION_HISTORY_TIMING.admissionOnly"]["maximum"], 1)
            self.assertNotIn("POINT_SET_TIMING.unexpectedMicros", stats)
            self.assertNotIn("POINT_SET_TIMING.receiveToDirtyMillis", stats)
            self.assertEqual(stats["RECOVERY_INBOX_TIMING.commit_us"],
                             dict(count=100, mean=50.5, maximum=100, p50=50, p95=95, p99=99))
            self.assertEqual(phase["perSecondIncludingReplay"]["committedGroups"], 10)
            self.assertEqual(stats["OBSERVATION_TRANSPORT_TIMING.oldestAckMillis"]["mean"], 51)
            self.assertEqual(stats["CALCULATION_HISTORY_TIMING.metadataMicros"]["p95"], 123)
            self.assertEqual(stats["CALCULATED_ALARM_TIMING.cache_hit"]["maximum"], 1)
            self.assertEqual(stats["HISTORY_PRODUCER_RETIRE_TIMING.commit_us"]["mean"], 778)
            self.assertEqual(stats["ALARM_PIPELINE_TIMING.wait_us"]["mean"], 43)
            self.assertEqual(stats["RECOVERY_CONNECTION_TIMING.open_us"]["mean"], 121)
            self.assertEqual(stats["RECOVERY_INPUT_TIMING.validate_us"]["mean"], 302)
            self.assertEqual(stats["RECOVERY_INBOX_TIMING.insert_statements"]["mean"], 3)
            self.assertEqual(stats["RECOVERY_INBOX_TIMING.max_execute_us"]["maximum"], 195)
            self.assertEqual(stats["RECOVERY_DISPATCH_SELECTED.frames"]["mean"], 2)
            row = result["measurements"]["recovery"]["timeline"][-1]
            self.assertEqual(row["beforeCommitSpan"], 200)
            self.assertEqual(row["afterCommitSpan"], 400)
            self.assertEqual(row["centerNextPerSecond"], 160)
            self.assertEqual(row["redoAgeBytes"], 1000)
            self.assertEqual(row["pagesFlushedPerSecond"], 240)

    def test_slow_samples_include_time_before_point_set_read(self):
        frame = dict(schemaVersion=1, at_ms=4000, waitMillis=1, sessionMicros=1900,
                     scopeMicros=30, snapshotMicros=50, enqueueMicros=20, totalMicros=2000,
                     pendingUpdates=0, pendingPoints=0, pendingSpanMillis=0,
                     newSamples=32, maxSampleAgeMillis=512, recheck=0)
        fast = dict(frame, maxSampleAgeMillis=0, newSamples=0, recheck=1)
        for key in ("at_ms", "pendingUpdates", "pendingPoints", "pendingSpanMillis"):
            del fast[key]
        bad = [dict(frame, newSamples=33), dict(frame, newSamples=0), dict(frame, recheck=2),
               dict(frame, maxSampleAgeMillis=60001), dict(fast, newSamples=1, maxSampleAgeMillis=500),
               dict(frame, maxSampleAgeMillis=499)]
        with tempfile.TemporaryDirectory() as tmp:
            logs = Path(tmp)
            (logs / "scada.log").write_text("".join(
                "POINT_SET_TIMING " + json.dumps(item) + "\n" for item in [frame, fast] + bad))
            result = recovery.parse_logs(logs, {"online": (3500, 4100)})
        self.assertEqual(result["unparsedRecords"], {"POINT_SET_TIMING": len(bad)})
        self.assertEqual(result["stalls"]["POINT_SET_TIMING"]["count"], 1)
        slow = {"arrivedAt": 3900, "maximumMilliseconds": 344}
        recovery.annotate_slow_frames([{"delivery": {"slowFrames": [slow]}}], result["stalls"])
        self.assertEqual(slow["sampledOverlap"], ["sampleToEnqueue"])

    def test_slow_point_set_frames_keep_bounded_notification_counts(self):
        frame = dict(schemaVersion=1, at_ms=3000, waitMillis=1, sessionMicros=2100000,
                     scopeMicros=30, snapshotMicros=50, enqueueMicros=20, totalMicros=2100100,
                     sessionQueueMicros=2098000, sessionBackendMicros=1800, sessionDispatchMicros=200,
                     pendingUpdates=64, pendingPoints=32, pendingSpanMillis=1000, secret="never-copy")
        bad = [dict(frame, pendingPoints=33), dict(frame, pendingSpanMillis=2101),
               dict(frame, pendingUpdates=1), dict(frame, at_ms=True), dict(frame, pendingPoints=0)]
        with tempfile.TemporaryDirectory() as temporary:
            path = Path(temporary)
            (path / "scada.log").write_text("".join(
                "POINT_SET_TIMING " + json.dumps(row) + "\n" for row in [frame] * 257 + bad))
            (path / "forward.log").write_text("POINT_SET_TIMING " + json.dumps(frame) + "\n")
            result = recovery.parse_logs(path, {"recovery": (1000, 4500)})
        self.assertEqual(result["unparsedRecords"]["POINT_SET_TIMING"], len(bad))
        group = result["stalls"]["POINT_SET_TIMING"]
        self.assertEqual((group["count"], group["omitted"], len(group["events"])), (257, 1, 256))
        self.assertEqual(group["events"][0], dict(phase="recovery", **{
            k: v for k, v in frame.items() if k not in ("schemaVersion", "secret")}))
        self.assertNotIn("never-copy", json.dumps(result))
        stats = result["phases"]["recovery"]["distributions"]
        self.assertEqual(stats["POINT_SET_TIMING.pendingUpdates"]["count"], 257)
        self.assertNotIn("POINT_SET_TIMING.at_ms", stats)

    def test_browser_measurement_distinguishes_missing_and_slow_samples(self):
        row = {"phase": "recovery", "client": 0, "expectedSamples": 5, "observedSamples": 4,
               "missingSamples": 1, "p95Milliseconds": None, "maximumMilliseconds": 1800,
               "latenciesMilliseconds": [11, 1000, 1001, 1800],
               "socket": {"generations": [{"socketErrors": 0, "resyncRequired": 1, "url": "private"},
                                          {"socketErrors": 0, "resyncRequired": 0}]}}
        result = recovery.browser_measurement(row, 1000)
        self.assertIsNone(result["p95Milliseconds"])
        self.assertEqual(result["missingSamples"], 1)
        self.assertEqual(result["observedOverLimit"], 2)
        self.assertIsNone(result["p99Milliseconds"])
        full = recovery.browser_measurement(dict(row, expectedSamples=4, missingSamples=0), 1500)
        self.assertEqual(full["p99Milliseconds"], 1800)
        self.assertEqual(full["observedOverOneSecond"], 2)
        self.assertEqual(full["observedOverLimit"], 1)
        self.assertEqual(result["socketTotals"], {"socketErrors": 0, "resyncRequired": 1})
        self.assertNotIn("private", str(result))
        self.assertNotIn("delivery", result)
        self.assertNotIn("observedOverLimit", recovery.browser_measurement(row, None))
        self.assertNotIn("observedOverLimit", recovery.browser_measurement({"observedSamples": 1}, 1000))

    def test_pipeline_pressure_separates_restarted_counters_and_failed_reads(self):
        journal = {"name": "forward-connection-journal", "status": "degraded",
                   "detail": "mode=memory; memoryPending=0; durablePending=0; failed=1; rejected=5"}
        counts = dict(accepted="320", committed="320", failedCycles="1", rejected="0", ramPending="0",
                      durablePending="0", oldestPendingMilliseconds="0", ignored="private")
        check = {"name": "calculation-history", "status": "degraded",
                 "detail": "rejected=0; last=private; stats=" + json.dumps(counts)}
        online = {"phase": "online mixed steady load", "health": {"checks": [journal]}}
        after = {"phase": "waiting for fresh recovery baseline",
                 "health": {"checks": [dict(journal, status="ok", detail="invalid")]}}
        result = recovery.pipeline_pressure({"windows": [online, online, after],
                                             "failureHealth": {"checks": [check]}})
        first = result["online"][journal["name"]]
        self.assertEqual(first["nonOk"], 2)
        self.assertEqual(first["maximum"]["rejected"], 5)
        self.assertEqual(result["waitingForBaseline"][journal["name"]]["unparsed"], 1)
        self.assertEqual(result["waitingForBaseline"][journal["name"]]["maximum"], {})
        history = result["failureHealth"][check["name"]]["maximum"]
        self.assertEqual((history["failedCycles"], history["ramPending"]), (1, 0))
        self.assertNotIn("private", str(result))

    def test_delivery_journals_report_failures_and_recovered_retries(self):
        names = ("runtime-audit", "network-log", "performance-log", "forward-connection-journal")
        counters = ("mode=memory; memoryPending=2; durablePending=0; committed=7; failed=0; "
                    "rejected=0; retries=1; conflicts=0; oldestPendingMs=201; storageError=0")
        result = recovery.pipeline_pressure({"finalHealth": {
            "checks": [dict(name=name, status="ok", detail=counters) for name in names]}})
        for name in names:
            row = result["finalHealth"][name]
            self.assertEqual((row["unparsed"], row["nonOk"]), (0, 0))
            self.assertEqual((row["maximum"]["committed"], row["maximum"]["retries"]), (7, 1))

    def test_interrupted_browser_retains_only_partial_delivery_diagnostics(self):
        dom = {"elapsedMilliseconds": 16065, "samples": [123], "private": "sensitive",
               "delivery": {"schemaVersion": 1, "matchedSamples": 512, "expectedFrameSampleShortfall": 0}}
        evidence = {"phase": "online mixed steady load", "failure": {"message": "unhealthy"},
                    "browser": [{"client": 1, "phase": "online"}],
                    "readerSockets": [{"client": n, "latestObservation": {"dom": dom}} for n in [0, 1]]}
        self.assertEqual(recovery.interrupted_delivery(evidence),
                         [{"client": 0, "phase": "online", "elapsedMilliseconds": 16065,
                           "delivery": {"schemaVersion": 1, "matchedSamples": 512}}])
        evidence["readerSockets"][0]["captureFailure"] = "unavailable"
        self.assertEqual(recovery.interrupted_delivery(evidence), [])
        evidence["phase"] = "stop only SCADA while source and Forward continue"
        self.assertEqual(recovery.interrupted_delivery(evidence), [])

    @unittest.skipUnless(shutil.which("node"), "Browser observation needs Node.js")
    def test_browser_delivery_pairs_exact_instants_and_bounds_frame_backlog(self):
        # Exercise the actual Playwright observer in isolation, without a page or a network.
        source = r"""
        const {installRenderObservation} = require("./tests/e2e/auxiliary_mixed_scenario.cjs");
        const epoch = 1700000000000;
        let clock = epoch, rows = [], inspect;
        Date.now = () => clock;
        global.window = {};
        global.MutationObserver = class {constructor(fn) {inspect = fn;} observe() {}};
        global.document = {querySelector: () => ({}), querySelectorAll: key => key.endsWith(" tr") ? rows : []};
        const pointNames = Object.fromEntries(Array.from({length: 32}, (_, i) => ["private-name"+i, "private-id"+i]));
        installRenderObservation({pointNames, wanted: "set", projectId: "project", revisionId: "v1"});
        const data = window.__auxRender;
        const socket = {referencesKey: "set", projectId: "project", activeRevisionId: "v1", clientClosedAt: null};
        const frame = (id, nanos, ms, override = {}) => data.onFrame({...socket, ...override}, [{
          pointId: "private-id"+id, state: {point: {receivedTime: {seconds: "1700000000", nanos}, value: "private-value"}}
        }], epoch + ms);
        const render = (id, nanos, ms) => {
          clock = epoch + ms;
          rows = [{querySelector: selector => selector.startsWith(".") ? {textContent: "private-name"+id}
            : {getAttribute: () => "秒 1700000000 · 纳秒 " + String(nanos).padStart(9, "0")}}];
          inspect();
        };
        frame(0, 9, 1, {referencesKey: "wrong"});
        frame(0, 9, 2, {activeRevisionId: "v0"});
        frame(0, 9, 3, {clientClosedAt: epoch});
        // 1 and 3 ns have identical floating-point UTC milliseconds.
        frame(0, 1, 10); frame(0, 1, 11); frame(0, 3, 12); frame(0, 2, 13);
        frame(0, 1000000000, 14);
        render(0, 3, 20); render(0, 2, 21);
        render(1, 3, 22); frame(1, 3, 23);
        frame(3, 100000000, 50);
        for (let n = 1; n <= 40; ++n) frame(2, n, 12000);
        render(3, 100000000, 13000);
        const initial = JSON.stringify({samples: data.samples, delivery: data.deliverySummary(2)});
        frame(4, 0, 499);
        frame(4, 1000000, 501);
        frame(4, 1000000, 800);
        for (let n = 41; n <= 130; ++n) frame(2, n, 13000);
        const truncated = data.deliverySummary(2);
        console.log(JSON.stringify({...JSON.parse(initial), truncated}));
        """
        evidence = json.loads(subprocess.check_output(["node", "-e", source], cwd=_test_root, timeout=10, text=True))
        self.assertNotIn("private", str(evidence))
        self.assertEqual(evidence["samples"], [20, 22, 12900])
        delivery = evidence["delivery"]
        self.assertEqual(len(delivery["slowFrames"]), 40)
        self.assertEqual(delivery["slowFrames"][0],
                         {"arrivedAt": 1700000012000, "slowSamples": 1, "maximumMilliseconds": 12000})
        truncated = evidence["truncated"]
        self.assertEqual(len(truncated["slowFrames"]), 128)
        self.assertEqual(truncated["slowFrames"][40]["maximumMilliseconds"], 500)
        self.assertEqual(truncated["omittedSlowFrames"], 3)
        self.assertEqual(truncated["forwardToFrame"]["aboveRange"], 130)
        self.assertEqual(delivery["frameSamples"], 44)
        self.assertEqual(delivery["expectedFrameSampleShortfall"], 58)
        self.assertEqual(delivery["matchedSamples"], 2)
        for kind in ("unmatchedDomSamples", "supersededBeforeDom", "lateFrameSamples",
                     "repeatedFrameReads", "olderFrameReads", "unavailableFrameTimes"):
            self.assertEqual(delivery[kind], 1, kind)
        self.assertEqual(delivery["evictedFrameSamples"], 8)
        self.assertEqual(delivery["pendingAtEnd"], 32)
        self.assertEqual(delivery["observerErrors"], 0)
        delivery.update(payload="private", pendingAtEnd=True)
        delivery["frameToDom"]["pointName"] = "private"
        result = recovery.browser_measurement(dict(delivery=delivery, p95Milliseconds=None), 1000)
        self.assertNotIn("private", str(result))
        self.assertNotIn("pendingAtEnd", result["delivery"])
        self.assertIsNone(result["p95Milliseconds"])
        stats = result["delivery"]
        self.assertEqual(stats["forwardToFrame"]["aboveRange"], 40)
        self.assertIsNone(stats["forwardToFrame"]["p95Milliseconds"])
        self.assertEqual(stats["matchedForwardToFrame"]["p95Milliseconds"], 12)
        self.assertEqual(stats["matchedForwardToFrame"]["negative"], 1)
        self.assertEqual(stats["frameToDom"]["p50Milliseconds"], 8)
        self.assertIsNone(stats["frameToDom"]["p95Milliseconds"])

    def test_fresh_gap_can_overlap_renewal_and_insert_with_a_fast_new_sample(self):
        inbox = ("at_ms 4000 success 1 records 1024 before_guard_us 1000 guard_wait_us 1000 "
                 "write_us 1900000 commit_us 10000 total_us 1912000 decode_us 100 bootstrap_us 10 "
                 "begin_us 10 baseline_us 1 stream_wait_us 2 load_us 3 stage_us 4 prepare_bind_us 5 "
                 "execute_us 1800000 insert_statements 2 insert_prepares 0 max_execute_us 1400000 "
                 "max_execute_index 1 max_execute_rows 512 max_execute_at_ms 3550 head_us 1000")
        session = "at_ms 3600 parallel 0 activity 1 queue_us 500 backend_us 2100000"
        with tempfile.TemporaryDirectory() as tmp:
            logs = Path(tmp)
            (logs / "scada.log").write_text(f"RECOVERY_INBOX_STALL {inbox}\nSESSION_READ_STALL {session}\n")
            stalls = recovery.parse_logs(logs, {"online": (1000, 5000)})["stalls"]
        gap = dict(arrivedAt=3800, arrivalGapMs=2150, receivedGapMs=2010, gapSamples=32, token="private")
        delivery = recovery.browser_delivery(dict(schemaVersion=1, freshGaps=[gap] * 129, slowFrames=[]))
        recovery.annotate_slow_frames([{"delivery": delivery}], stalls)
        self.assertEqual(len(delivery["freshGaps"]), 128)
        self.assertEqual(delivery["omittedFreshGaps"], 1)
        self.assertEqual(delivery["freshGaps"][0]["sampledOverlap"], ["inboxTransaction", "longestInsert", "renewal"])
        self.assertNotIn("private", str(delivery))
        with self.assertRaises(ValueError):
            recovery.stall_record("RECOVERY_INBOX_STALL", inbox.replace("max_execute_index 1", "max_execute_index 3"))
        with self.assertRaises(ValueError):
            recovery.stall_record("SESSION_READ_STALL", session.replace("parallel 0", "parallel 2"))

    def test_inbox_and_ack_stalls_correlate_only_retained_slow_frames(self):
        pressure = "POINT_ACK_PRESSURE at_ms 1800 alarm true physical false calculated false\n"
        release = "POINT_ACK_RELEASE at_ms 2410 held_ms 610 requested true preview_batches 4 preview_updates 150\n"
        inbox = ("RECOVERY_INBOX_STALL at_ms 2500 success 1 records 2048 before_guard_us 5000 "
                 "guard_wait_us 5000 write_us 190000 commit_us 100001 total_us 300001 private_us 499\n")
        guard = ('RECOVERY_GUARD_FAILURE at_ms 4000 stage "HISTORY_RETENTION_GUARD_LOCK_MYSQL_2013" '
                 'guard_wait_us 550000\n')
        timings = ("EVENT_HISTORY_APPEND_TIMING", "ALARM_EVENT_RECOVERY_TIMING",
                   "EVENT_INBOX_APPEND_TIMING", "EVENT_CHECKPOINT_TIMING")
        with tempfile.TemporaryDirectory() as tmp:
            logs = Path(tmp)
            (logs / "forward.log").write_text(pressure + release + inbox)
            (logs / "scada.log").write_text(
                "2026-12-25T09:00:00.000Z " + pressure + release + inbox + guard
                + "".join(f"{kind} guard_wait_us 3 guard_hold_us 9 private_us 88\n" for kind in timings)
                + pressure.replace("1800", "123.2") + release.replace("true", "2")
                + inbox.replace("success 1", "success 0.5") + guard.replace("4000", "0")
                + "服务端已停止\n" + pressure.replace("1800", "4300") * 257)
            result = recovery.parse_logs(logs, {"online": (1000, 2999), "recovery": (4000, 5000)})
        self.assertNotIn("private", str(result))
        stalls = result["stalls"]
        self.assertEqual(result["unparsedRecords"], {key: 1 for key in stalls})
        self.assertEqual(stalls["POINT_ACK_PRESSURE"]["count"], 258)
        self.assertEqual(stalls["POINT_ACK_PRESSURE"]["omitted"], 2)
        self.assertEqual(len(stalls["POINT_ACK_PRESSURE"]["events"]), 256)
        self.assertEqual(stalls["POINT_ACK_PRESSURE"]["events"][-1]["phase"], "recovery")
        self.assertEqual(stalls["POINT_ACK_RELEASE"]["events"][0]["requested"], 1)
        self.assertEqual(stalls["RECOVERY_GUARD_FAILURE"]["events"][0]["mysqlError"], 2013)
        self.assertEqual(result["phases"]["recovery"]["distributions"]["POINT_ACK_PRESSURE.alarm"]["count"], 257)
        for kind in timings:
            self.assertEqual(result["phases"]["beforeStopUntimed"]["distributions"][kind + ".guard_hold_us"]["maximum"], 9)
        online = result["phases"]["online"]
        self.assertEqual(online["distributions"]["RECOVERY_INBOX_STALL.groupRows"]["maximum"], 2048)
        self.assertEqual(online["perSecondIncludingReplay"], {})
        frame = {"arrivedAt": 2399, "slowSamples": 3, "maximumMilliseconds": 550, "data": "private"}
        delivery = recovery.browser_delivery({"schemaVersion": 1, "slowFrames": [
            frame, dict(frame, arrivedAt=2398), dict(frame, arrivedAt=4000), dict(frame, arrivedAt=5000),
            dict(frame, arrivedAt=False), dict(frame, slowSamples="private"), dict(frame, maximumMilliseconds=499)]})
        self.assertNotIn("private", str(delivery))
        recovery.annotate_slow_frames([{"delivery": delivery}], stalls)
        self.assertEqual([r["sampledOverlap"] for r in delivery["slowFrames"]], [
            ["pointAckHold", "inboxTransaction", "inboxCommit"], ["pointAckHold", "inboxTransaction"],
            ["failedGuardWait"], []])

    @unittest.skipUnless(shutil.which("node"), "Browser observation needs Node.js")
    def test_browser_handoff_attributes_late_dom_to_its_frame_and_confirms_the_boundary(self):
        source = r"""
        const {installRenderObservation} = require("./tests/e2e/auxiliary_mixed_scenario.cjs");
        const epoch = 1700000000000, before = "private-first", after = "private-next";
        let clock, rows, inspect;
        Date.now = () => epoch + clock;
        global.MutationObserver = class {constructor(fn) {inspect = fn;} observe() {}};
        global.document = {querySelector: () => ({}), querySelectorAll: key => key.endsWith(" tr") ? rows : []};
        const socket = {id: 1, referencesKey: "set", projectId: "p", activeRevisionId: "r", clientClosedAt: null};
        function start(extra = {}) {
          clock = 10000;
          global.window = {__auxTransport: {sockets: [{...socket, ...extra}]}};
          installRenderObservation({pointNames: {name: "id"}, wanted: "set", projectId: "p", revisionId: "r",
            recovery: {started: epoch, pointStreamId: before, socketId: 1}});
        }
        const summary = () => window.__auxRender.deliverySummary(1);
        function frame(sec, arrival, stream) {
          clock = arrival;
          window.__auxRender.onFrame(socket, [{pointId: "id", state: {point: {
            receivedTime: {seconds: String(1700000000+sec), nanos: 0}}}}], Date.now(), stream);
        }
        function dom(sec, time) {
          clock = time;
          rows = [{querySelector: key => key.startsWith(".") ? {textContent: "name"}
            : {getAttribute: () => "秒 "+(1700000000+sec)+" · 纳秒 000000000"}}];
          inspect();
        }
        start();
        const result = {empty: summary()};
        frame(10, 11000, before); frame(10, 11200, null);
        result.unchanged = summary();
        frame(10, 11500, after); // First business frame repeats the prior timestamp.
        dom(10, 11600);
        result.repeat = summary();
        frame(11, 18100, after); dom(11, 18103);
        frame(21, 21500, after); dom(21, 21504);
        result.switched = summary();
        frame(22, 22001, before);
        result.reversed = summary();
        start({streamChanges: 1, beforeChangeAt: epoch + 4100, firstChangedAt: epoch + 5000,
               lastCurrentStreamId: after});
        frame(10, 11000, after);
        result.early = summary();
        console.log(JSON.stringify(result));
        """
        raw = json.loads(subprocess.check_output(["node", "-e", source], cwd=_test_root, timeout=10, text=True))

        def handoff(key, business="private-next", boundary="private-next"):
            client = {"client": 0, "pointStreamId": "private-first", "businessStreamId": business}
            context = {"recoveryTiming": {"clients": [client, None]},
                       "liveCatchup": {"businessBoundary": {"pointStreamId": boundary}}}
            row = {"client": 0, "phase": "recovery", "delivery": raw[key]}
            result = recovery.browser_measurement(row, 1000, context)
            self.assertNotIn("private", str(result))
            return result["handoff"]

        self.assertEqual(handoff("empty")["status"], "noFrames")
        self.assertEqual(handoff("unchanged")["status"], "notObserved")
        self.assertEqual(handoff("unchanged", "private-first", "private-first")["status"], "businessOnly")
        self.assertEqual(handoff("reversed")["status"], "unexpectedStream")
        self.assertEqual(handoff("switched", boundary="other")["status"], "unverified")
        self.assertNotIn("firstBusinessMilliseconds", handoff("switched", boundary="other"))
        self.assertNotIn("freshGapMilliseconds", handoff("repeat"))
        self.assertEqual(handoff("repeat")["opening"]["freshFrames"], 0)
        early = handoff("early")
        self.assertTrue(early["changedBeforeWindow"])
        self.assertEqual(early["frameGapMilliseconds"], 900)
        self.assertNotIn("domGapMilliseconds", early)
        switched = handoff("switched")
        self.assertEqual(switched["status"], "switched")
        self.assertEqual(switched["untrustedFrames"], 1)
        self.assertEqual(switched["firstBusinessMilliseconds"], 11500)
        self.assertEqual(switched["frameGapMilliseconds"], 500)
        self.assertEqual(switched["freshGapMilliseconds"], 7100)
        self.assertEqual(switched["domGapMilliseconds"], 6503)
        self.assertEqual(switched["initial"]["frameToDom"]["maximumMilliseconds"], 600)
        self.assertEqual(switched["initial"]["forwardToFrame"]["overOneSecond"], 0)
        self.assertEqual(switched["opening"]["forwardToFrame"]["p99Milliseconds"], 7100)
        self.assertEqual(switched["opening"]["forwardToFrame"]["peakAtMilliseconds"], 18100)
        self.assertEqual(switched["opening"]["forwardToDom"]["overOneSecond"], 1)
        self.assertEqual(switched["opening"]["frameToDom"]["p99Milliseconds"], 3)
        self.assertEqual(switched["later"]["forwardToDom"]["maximumMilliseconds"], 504)

    def test_replay_pacing_counts_only_forward_transitions(self):
        with tempfile.TemporaryDirectory() as tmp:
            logs = Path(tmp)
            prefix = "OBSERVATION_REPLAY_PACING active "
            on = prefix + "1 unsent 200000 receipt_ms 230 delayed_reads 0 private-tag 77\n"
            off = prefix + "0 unsent 16000 receipt_ms 92 delayed_reads 100\n"
            (logs / "scada.log").write_text(on)
            (logs / "forward.log").write_text("SCADA managed session disconnected\n"
                                              + on + off + on.replace("active 1", "active 2"))
            result = recovery.parse_logs(logs, {})
        self.assertNotIn("private-tag", json.dumps(result))
        self.assertEqual(result["unparsedRecords"], {"OBSERVATION_REPLAY_PACING": 1})
        metrics = result["phases"]["afterStopUntimed"]["distributions"]
        self.assertEqual(metrics["OBSERVATION_REPLAY_PACING.active"]["count"], 2)
        self.assertEqual(metrics["OBSERVATION_REPLAY_PACING.delayed_reads"]["maximum"], 100)

    def test_pacing_progress_includes_unconfirmed_frames(self):
        with tempfile.TemporaryDirectory() as tmp:
            logs = Path(tmp)
            on = ("OBSERVATION_REPLAY_PACING active 1 unsent 150000 receipt_ms 214 "
                  "delayed_reads 90 interval_ms 235 unconfirmed 152048\n")
            off = ("OBSERVATION_REPLAY_PACING active 0 unsent 15500 receipt_ms 170 "
                   "delayed_reads 901 interval_ms 0 unconfirmed 15500\n")
            (logs / "forward.log").write_text(on + off + on.replace("152048", "1")
                                              + off.replace("interval_ms 0", "interval_ms 220"))
            result = recovery.parse_logs(logs, {})
        self.assertEqual(result["unparsedRecords"], {"OBSERVATION_REPLAY_PACING": 2})
        d = result["phases"]["beforeStopUntimed"]["distributions"]
        self.assertEqual(d["OBSERVATION_REPLAY_PACING.unconfirmed"]["maximum"], 152048)
        self.assertEqual(d["OBSERVATION_REPLAY_PACING.interval_ms"]["count"], 2)

    def test_forward_queue_rejections_include_untimed_limits_and_preserve_writer_context(self):
        event = {"schemaVersion": 1, "limit": "writes", "pendingWrites": 16100,
                 "pendingBytes": "22540000", "incomingWrites": 748, "incomingBytes": "1047200",
                 "maximumPendingWrites": 16384, "maximumPendingBytes": "33554432",
                 "writerPhase": "commit", "writerPhaseMicros": "3765432", "streamId": "private-tag"}
        timing = {"peakPendingWrites": 16100, "peakPendingBytes": "22540000",
                  "lastQueueWaitMicros": "23", "maximumQueueWaitMicros": "41",
                  "lastCommitMicros": "12", "maximumCommitMicros": "94",
                  "lastWriteMicros": "54", "maximumWriteMicros": "126",
                  "lastInsertMicros": "8", "lastReceiptMicros": "30", "lastReadMicros": "60",
                  "groupedCommits": "9"}
        with tempfile.TemporaryDirectory() as tmp:
            logs = Path(tmp)
            marker = "OBSERVATION_PENDING_REJECTED "
            stamp = "2026-12-27T01:00:00.000Z "
            start = recovery.milliseconds(stamp.strip())
            (logs / "scada.log").write_text(marker + json.dumps(event) + "\n")
            (logs / "forward.log").write_text(
                "private-tag " + marker + json.dumps(event) + "\n"
                + stamp + marker + json.dumps(dict(event, pendingWrites=12000, pendingBytes="33000000",
                                                    limit="bytes", writerPhase="read")) + "\n"
                + stamp + "OBSERVATION_TRANSPORT_TIMING " + json.dumps(dict(timing, nodeId="private-tag")) + "\n"
                + "SCADA managed session disconnected\n"
                + marker + json.dumps(dict(event, pendingBytes="33000000", limit="both",
                                           writerPhase="checkpoint", writerPhaseMicros="42")) + "\n")
            result = recovery.parse_logs(logs, {"online": (start, start + 1000)})
        self.assertNotIn("private-tag", json.dumps(result))
        self.assertEqual(result["unparsedRecords"], {})
        rejected = result["pendingRejections"]
        self.assertEqual(rejected["count"], 3)
        self.assertEqual(rejected["byLimit"], {"writes": 1, "bytes": 1, "both": 1})
        self.assertEqual(rejected["byWriterPhase"], {"commit": 1, "read": 1, "checkpoint": 1})
        self.assertEqual(rejected["first"]["phase"], "beforeStopUntimed")
        self.assertEqual(rejected["first"]["writerPhaseMicros"], 3765432)
        self.assertEqual(rejected["first"]["incomingWrites"], 748)
        self.assertEqual(rejected["last"]["phase"], "afterStopUntimed")
        self.assertEqual(rejected["last"]["maximumPendingBytes"], 33554432)
        self.assertEqual(rejected["last"]["writerPhaseMicros"], 42)
        metrics = result["phases"]["online"]["distributions"]
        self.assertEqual(metrics["OBSERVATION_PENDING_REJECTED.pendingWrites"]["maximum"], 12000)
        for key, value in timing.items():
            self.assertEqual(metrics["OBSERVATION_TRANSPORT_TIMING." + key]["maximum"], int(value))

    def test_forward_queue_rejection_discards_invalid_records_without_echoing_values(self):
        event = {"schemaVersion": 1, "limit": "writes", "pendingWrites": 16000,
                 "pendingBytes": "20000000", "incomingWrites": 512, "incomingBytes": "640000",
                 "maximumPendingWrites": 16384, "maximumPendingBytes": "33554432",
                 "writerPhase": "notify", "writerPhaseMicros": "3"}
        invalid = [dict(event, **change) for change in (
            {"schemaVersion": True}, {"schemaVersion": 2}, {"limit": "private-tag"},
            {"writerPhase": "private-tag"}, {"writerPhaseMicros": "3.5"}, {"pendingWrites": -1},
            {"pendingBytes": "private-tag"}, {"pendingBytes": 20}, {"incomingWrites": True},
            {"pendingWrites": 17000}, {"limit": "both"}, {"incomingWrites": 384},
            {"incomingBytes": "0"}, {"maximumPendingBytes": str(2**64)}, {"maximumPendingWrites": 0})]
        invalid += [{}, [], None]
        with tempfile.TemporaryDirectory() as tmp:
            logs = Path(tmp)
            (logs / "forward.log").write_text(
                "OBSERVATION_PENDING_REJECTED {private-tag\n"
                + "".join("OBSERVATION_PENDING_REJECTED " + json.dumps(e) + "\n" for e in invalid)
                + 'OBSERVATION_TRANSPORT_TIMING {"peakPendingWrites":false}\n')
            result = recovery.parse_logs(logs, {})
        self.assertEqual(result, {"phases": {}, "unparsedRecords": {
            "OBSERVATION_PENDING_REJECTED": len(invalid) + 1, "OBSERVATION_TRANSPORT_TIMING": 1}})

    def test_calculated_alarms_include_pre_restart_and_baseline_failures(self):
        def health(detail="rejected=0; failed=0", status="ok"):
            return {"checks": [{"name": "calculated-alarms", "status": status, "detail": detail}]}

        windows = [{"phase": phase, "health": health()} for phase in
                   ("online mixed steady load", "waiting for fresh recovery baseline", "live recovery")]
        data = {"windows": windows, "beforeOutage": {"health": health()}, "finalHealth": health(), "complete": True}
        self.assertEqual(recovery.calculated_alarm_health(data), {
            "healthy": True, "samples": 5, "missing": 0, "maxRejected": 0, "maxFailed": 0})
        for bad in (None, {"checks": []}, health("rejected=0"), health("failed=0; failed=0"),
                    health(status="degraded"), health("rejected=0; failed=1")):
            windows[1]["health"] = bad
            self.assertFalse(recovery.calculated_alarm_health(data)["healthy"])
        windows.pop(1)
        self.assertEqual(recovery.calculated_alarm_health(data)["missing"], 1)
        data["complete"] = False
        data["beforeOutage"]["health"] = health("pending=0; rejected=12; failed=13; active=0")
        self.assertEqual(recovery.calculated_alarm_health(data), {
            "healthy": False, "samples": 4, "missing": 0, "maxRejected": 12, "maxFailed": 13})

    def test_recovery_profiles_are_explicit_and_durable(self):
        def settings(profile=None, capacity=False, mode="smoke"):
            args = argparse.Namespace(mysql_recovery_profile=profile, mysql_capacity_profile=capacity,
                                      auxiliary_mixed=mode, auxiliary_rtdb_points=0, partition_history=False)
            return minimal.expected_mysql_settings(minimal.mysql_profile_options(args))

        self.assertEqual(settings(), {})
        durable = {"innodb_flush_log_at_trx_commit": "1", "sync_binlog": "1"}
        self.assertEqual(settings("stock"), durable)
        self.assertEqual(settings("redo"), {**durable, "innodb_redo_log_capacity": "268435456"})
        self.assertEqual(settings("io"), {**durable, "innodb_io_capacity": "2000", "innodb_io_capacity_max": "4000"})
        self.assertEqual(settings("buffer"), {**durable, "innodb_buffer_pool_size": "536870912"})
        self.assertEqual(settings("buffer-redo"), {**settings("buffer"), **settings("redo")})
        managed = {**durable, "innodb_buffer_pool_size": "67108864", "log_bin": "OFF", "max_allowed_packet": "268435456"}
        self.assertEqual(settings("managed"), managed)
        self.assertEqual(settings("managed-redo-io"), {**managed, **settings("redo"), **settings("io")})
        self.assertEqual(settings("direct"), {**settings("odirect"), **settings("fdatasync")})
        self.assertEqual(settings("managed-capacity"), {**managed, **settings(capacity=True)})
        self.assertEqual(settings(capacity=True), {**settings("buffer"), **settings("redo"), **settings("io"),
                                                   **settings("flush"), **settings("direct")})
        for profile in minimal.MYSQL_RECOVERY_PROFILES:
            with self.subTest(profile=profile):
                self.assertTrue(durable.items() <= settings(profile).items())
                with self.assertRaises(RuntimeError):
                    settings(profile, mode=None)
                with self.assertRaises(RuntimeError):
                    settings(profile, capacity=True)
        with contextlib.redirect_stderr(io.StringIO()), self.assertRaises(SystemExit):
            minimal.create_parser().parse_args(["--build-dir", "/tmp", "--mysql-recovery-profile", "redo",
                                                 "--mysql-capacity-profile"])

    def test_pressure_probe_never_runs_in_acceptance_or_control_groups(self):
        for mode, profiles, diagnostic in (("qualified", ["managed"], True), ("smoke", ["managed"], False),
                                           ("smoke", ["stock"], True), ("smoke", ["managed", "capacity"], True)):
            args = argparse.Namespace(mode=mode, profiles=profiles, diagnostics=diagnostic, pressure_probe=True)
            with self.assertRaisesRegex(RuntimeError, "Pressure probe"):
                mysql_benchmark.benchmark(args)
        for mode, profile in (("qualified", "managed"), ("smoke", "stock"), (None, None)):
            with self.assertRaisesRegex(RuntimeError, "pressure probe"):
                minimal.mysql_profile_options(argparse.Namespace(
                    auxiliary_pressure_probe=True, mysql_recovery_profile=profile, auxiliary_mixed=mode))
        args = argparse.Namespace(auxiliary_pressure_probe=True, mysql_recovery_profile="managed",
                                  auxiliary_mixed="smoke", mysql_capacity_profile=False)
        normal = argparse.Namespace(**{**vars(args), "auxiliary_pressure_probe": False})
        self.assertEqual(minimal.mysql_profile_options(args), minimal.mysql_profile_options(normal))

    def test_recovery_windows_distinguish_backlog_from_live_writes(self):
        def row(second, raw, pending, writes, ps):
            sample = {"elapsedMilliseconds": second * 1000, "pendingSequenceSpan": pending,
                      "centerNext": raw, "sourceCompleted": second * 4000}
            return {**sample, **recovery.mysql_readings({
                "Innodb_redo_log_current_lsn": str(2**60 + second * 120),
                "Innodb_redo_log_checkpoint_lsn": str(2**60 + second * 100),
                "Innodb_redo_log_capacity_resized": "1000",
                "Innodb_buffer_pool_pages_dirty": "100", "Innodb_buffer_pool_pages_total": "500",
                "Innodb_row_lock_time": str(second * 3), "Innodb_row_lock_waits": str(second),
                "Innodb_data_file_write_count": str(writes),
                "Com_commit": str(2**60 + second * 17), "Innodb_log_writes": str(second * 19),
                "Innodb_redo_file_misc_count": str(writes),
                "Innodb_redo_file_misc_picoseconds": str(2**60 + ps * 2),
                "Innodb_data_file_write_picoseconds": str(2**60 + ps),
                "Innodb_redo_file_write_count": "1", "Innodb_redo_file_write_picoseconds": None})}

        rows = [row(5, 100, 35000, 1, 0), row(10, 30100, 25000, 4, 9000000),
                row(31, 129100, 1500, 11, 12000000), row(41, 169100, 1500, 11, 12000000),
                {"elapsedMilliseconds": 45000, "centerNext": 188100, "pendingSequenceSpan": 0}]
        result = recovery.recovery_windows(rows, {"firstCurrentMilliseconds": 16000, "bothCurrentMilliseconds": 18000})
        waiting, live = result["waitingForCurrent"], result["afterBothCurrent"]
        self.assertEqual(waiting["centerNextPerSecond"], 6000)
        self.assertEqual(waiting["dataFileMeanWriteUs"], 3)
        self.assertEqual(waiting["redoFileMeanMiscUs"], 6)
        self.assertEqual(waiting["explicitCommitsPerSecond"], 17)
        self.assertEqual(waiting["logWritesPerSecond"], 19)
        self.assertIsNone(waiting["dataFileMeanMiscUs"])
        self.assertIsNone(live["redoFileMeanMiscUs"])
        self.assertEqual(waiting["rowLockWaitsDelta"], 5)
        self.assertEqual(waiting["rowLockMillisecondsDelta"], 15)
        self.assertIsNone(waiting["redoFileMeanWriteUs"])
        self.assertEqual(live, result["after30Seconds"])
        self.assertEqual(live["centerNextPerSecond"], 4000)
        self.assertEqual(live["checkpointProgressInRedoCapacities"], 1.0)
        self.assertEqual(live["redoAgeBytes"]["end"], 820)
        self.assertEqual(live["dirtyPercent"]["start"], 20)
        self.assertIsNone(live["dataFileMeanWriteUs"])
        self.assertEqual(result["observed"]["toMilliseconds"], 41000)
        self.assertEqual(result["observed"]["dataFileMeanWriteUs"], 1.2)
        self.assertIsNone(recovery.recovery_windows(rows, {})["afterBothCurrent"])
        self.assertIsNone(result["bothUntilBoundaryObserved"])
        split = recovery.recovery_windows(rows, {"bothCurrentMilliseconds": 4000, "businessBoundaryObservedMilliseconds": 31000})
        self.assertEqual(split["bothUntilBoundaryObserved"]["toMilliseconds"], 10000)
        self.assertEqual(split["afterBoundaryObserved"]["fromMilliseconds"], 31000)
        self.assertIsNone(recovery.interval(rows[:1]))
        self.assertEqual(recovery.mysql_readings({"Innodb_redo_log_checkpoint_lsn": None}), {})
        flat = mysql_benchmark.comparison({
            "directory": "01-io", "status": "failed", "onlineWindow": waiting, "recoveryWindows": result,
            "recoveryTiming": {"clients": [None, {"currentMilliseconds": 17000}]}})
        self.assertEqual(flat["onlineMaxDirtyPercent"], 20)
        self.assertEqual(flat["after30sCenterPerSecond"], 4000)
        self.assertIsNone(flat["clientAMs"])
        self.assertEqual(flat["clientBMs"], 17000)
        self.assertIsNone(flat["bothCurrentMs"])
        self.assertIsNone(flat["bothOfflineRemaining"])
        flat = mysql_benchmark.comparison({"directory": "01", "status": "passed", "recoveryTiming": {
            "firstCurrentBacklog": {"pendingSequenceSpan": "12345"},
            "bothCurrentBacklog": {"offlineRemaining": "0"}, "businessBoundaryObservedMilliseconds": 31000}})
        self.assertEqual(flat["firstPending"], "12345")
        self.assertEqual(flat["bothOfflineRemaining"], "0")
        self.assertEqual(flat["businessBoundaryObservedMs"], 31000)

    def test_shutdown_failure_still_reaps_disposable_database(self):
        for error in (subprocess.TimeoutExpired("mysql", 10), KeyboardInterrupt()):
            with self.subTest(error=type(error)):
                daemon = Mock()
                daemon.poll.return_value = None
                daemon.wait.side_effect = [subprocess.TimeoutExpired("mysqld", 90), 0]
                with patch.object(minimal.subprocess, "run", side_effect=error), self.assertRaises(type(error)):
                    minimal.stop_disposable_mysql(daemon, ["mysql"], {})
                daemon.kill.assert_called_once()
                self.assertEqual(daemon.wait.call_count, 2)

    def test_disposable_mysql_late_socket_still_receives_shutdown(self):
        daemon = Mock()
        daemon.poll.return_value = None
        daemon.wait.side_effect = [subprocess.TimeoutExpired("mysqld", 1), 0]
        command = ["mysql", "--protocol=SOCKET", "--socket=/tmp/private-test/mysql.sock"]
        with patch.object(minimal.subprocess, "run",
                          side_effect=[Mock(returncode=1), Mock(returncode=0)]) as run:
            minimal.stop_disposable_mysql(daemon, command, {})
        self.assertEqual([c.args[0] for c in run.call_args_list], [command + ["-e", "SHUTDOWN"]] * 2)
        daemon.kill.assert_not_called()

    def test_serial_recovery_benchmark_failures_do_not_become_success(self):
        targets = json.loads((_test_root / "tests/performance/auxiliary-mixed-targets.json").read_text())

        def failed_trial(folder, build, browser, programs, profile):
            # A controlled workload timeout must preserve later repetitions.
            evidence = {"schemaVersion": 1, "scope": "auxiliary-mixed-real-chain",
                        "mode": "smoke", "profile": targets["modes"]["smoke"], "targets": targets,
                        "mysqlProfile": profile, "mysqlConfiguration": {"version": "8.0.46"},
                        "phase": "recovery", "complete": False, "failure": {"message": "timeout"},
                        "failureRuntime": {"source": {"completed": "701"},
                                           "observations": {"pendingSequenceSpan": "0"}},
                        "finishedAt": "2026-12-26T01:00:00.000Z", "windows": [{"phase": "online"}]}
            if folder.name.startswith("02-"):
                evidence.update(source={"completed": "699"}, rawConservation={"count": "698"}, liveRecoveryEnd={
                    "runtime": {"observations": {"pendingSequenceSpan": "47"}}})
            (folder / "auxiliary.json").write_text(json.dumps(evidence))
            receipt = {"schemaVersion": 1, "mysqlStopped": True, "ephemeralDataAndSecretsDeleted": True,
                       "browserClosed": True, "fixtureStopped": True, "fixtureExitedNormally": True,
                       "fixtureFilesDeleted": True, "interrupted": False, "cleanupCompleted": True}
            (folder / "cleanup.json").write_text(json.dumps(receipt))
            (folder / "auxiliary.json.runtime-cleanup.json").write_text(json.dumps(receipt))
            return 1

        def changed(folder, build, browser, programs, profile, mode, diagnostics, pressure_probe):
            self.assertFalse(pressure_probe)
            self.assertEqual((mode, diagnostics), (args.mode, args.diagnostics))
            code = failed_trial(folder, build, browser, programs, profile)
            if cause == "qualified":
                path = folder / "auxiliary.json"
                path.write_text(json.dumps({**json.loads(path.read_text()), "mode": mode,
                                            "profile": targets["modes"][mode]}))
            elif cause == "binary":
                programs["scada"].write_text("#!/bin/sh\nexit 1\n")
            elif cause == "cleanup":
                (folder / "cleanup.json").unlink()
            elif cause == "profile":
                path = folder / "auxiliary.json"
                path.write_text(json.dumps({**json.loads(path.read_text()), "mysqlProfile": "io"}))
            elif cause == "interrupt":
                raise KeyboardInterrupt
            return code

        for cause in ("workload", "qualified", "wrong-mode", "cleanup", "binary", "profile", "interrupt"):
            with self.subTest(cause=cause), tempfile.TemporaryDirectory() as tmp:
                root = Path(tmp)
                for suffix in ("server/app/powercommscada-server", "server/forward/powercomm-forwarderd",
                               "tests/integration/powercommscada_minimal_loop_fixture"):
                    self.executable(root / suffix)
                args = argparse.Namespace(build_dir=root, browser=self.executable(root / "browser"),
                                          output=root / "run", profiles=["stock", "stock"],
                                          mode="qualified" if cause in ("qualified", "wrong-mode") else "smoke",
                                          diagnostics=cause == "qualified")
                with patch.object(mysql_benchmark, "run_trial", side_effect=changed), \
                        contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(io.StringIO()):
                    rc = mysql_benchmark.benchmark(args)
                index = json.loads((args.output / "index.json").read_text())
                if cause in ("workload", "qualified"):
                    self.assertTrue(all(r["mode"] == args.mode and r["diagnostics"] == args.diagnostics
                                        for r in index["runs"]))
                    self.assertEqual((rc, index["status"]), (1, "failed"))
                    self.assertEqual([r["directory"] for r in index["runs"]], ["01-stock", "02-stock"])
                    self.assertTrue(all(r["status"] == "failed" for r in index["runs"]))
                    late_failure = mysql_benchmark.comparison(index["runs"][1])
                    self.assertEqual(late_failure["rawCount"], "698")
                    self.assertIsNone(late_failure["conserved"])
                    self.assertEqual([(r["sourceCompleted"], r["sourcePhase"], r["lastPendingSpan"],
                                       r["lastPendingPhase"]) for r in index["runs"]],
                                     [("701", "failure", "0", "failure"), ("699", "stopped", "47", "liveEnd")])
                else:
                    self.assertEqual(len(index["runs"]), 1)
                    self.assertEqual((rc, index["status"]), (130, "interrupted") if cause == "interrupt" else (2, "stopped"))
                    if cause == "interrupt":
                        self.assertTrue(index["runs"][0]["cleanup"]["cleanup.json"])
                    if cause == "cleanup":
                        self.assertIsNone(index["runs"][0]["cleanup"]["cleanup.json"])
                with self.assertRaises(FileExistsError):
                    mysql_benchmark.benchmark(args)

    def test_mixed_browser_timeout_first_allows_owned_node_cleanup(self):
        child = Mock(pid=43210)
        expired = subprocess.TimeoutExpired(["node", "mixed.cjs"], 1)
        child.wait.side_effect = [expired, 143]
        child.poll.return_value = None
        with patch.object(minimal.subprocess, "Popen", return_value=child) as popen, \
                patch.object(minimal.os, "killpg") as kill_group:
            with self.assertRaises(subprocess.TimeoutExpired):
                minimal.run_mixed_browser(["node", "mixed.cjs"], {"PATH": "/tools"}, 1)
        self.assertTrue(popen.call_args.kwargs["start_new_session"])
        child.send_signal.assert_called_once_with(signal.SIGTERM)
        self.assertEqual([call.kwargs["timeout"] for call in child.wait.call_args_list], [1, 45])
        kill_group.assert_not_called()

    def test_mixed_browser_stuck_cleanup_kills_only_its_created_session(self):
        child = Mock(pid=43211)
        child.wait.side_effect = [subprocess.TimeoutExpired(["node"], 1),
                                  subprocess.TimeoutExpired(["node"], 45), -signal.SIGKILL]
        child.poll.return_value = None
        with patch.object(minimal.subprocess, "Popen", return_value=child), \
                patch.object(minimal.os, "killpg") as kill_group:
            with self.assertRaises(subprocess.TimeoutExpired):
                minimal.run_mixed_browser(["node"], {}, 1)
        child.send_signal.assert_called_once_with(signal.SIGTERM)
        kill_group.assert_called_once_with(child.pid, signal.SIGKILL)
        self.assertEqual([call.kwargs["timeout"] for call in child.wait.call_args_list], [1, 45, 10])

    def test_mixed_browser_interrupt_cleans_and_cannot_report_success(self):
        child = Mock(pid=43212)
        child.wait.side_effect = [KeyboardInterrupt(), 143]
        child.poll.return_value = None
        with patch.object(minimal.subprocess, "Popen", return_value=child), \
                patch.object(minimal.os, "killpg") as kill_group:
            with self.assertRaises(KeyboardInterrupt):
                minimal.run_mixed_browser(["node"], {}, 300)
        child.send_signal.assert_called_once_with(signal.SIGTERM)
        kill_group.assert_not_called()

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
