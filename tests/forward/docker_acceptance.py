#!/usr/bin/env python3
"""Run the packaged daemon and real IEC104 peers in a clean, offline Ubuntu container."""
import argparse
from collections import deque
from datetime import datetime, timezone
import hashlib
import json
import math
import os
import platform
from pathlib import Path
import re
import selectors
import signal
import shutil
import subprocess
import sys
import tempfile
import time
import uuid

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "packaging/legacy/forward-v1"))
from deploy import extract_package, verify_package

MMS_ACCEPTANCE_PATHS = frozenset(("reports->IEC104", "IEC104->Server"))


class AcceptanceCancelled(KeyboardInterrupt):
    pass


def cancel_acceptance(signum, _frame):
    # A second termination request must not interrupt child/container cleanup.
    signal.signal(signum, signal.SIG_IGN)
    raise AcceptanceCancelled(signal.Signals(signum).name)


class Transcript:
    """Drain all output while keeping diagnostic memory and disk usage bounded."""
    def __init__(self, log_path, samples_path=None, log_limit=64 * 1024 * 1024,
                 sample_limit=64 * 1024 * 1024, tail_limit=65536):
        self.log = Path(log_path).open("wb")
        self.samples_file = Path(samples_path).open("wb") if samples_path else None
        self.log_limit, self.sample_limit, self.tail_limit = log_limit, sample_limit, tail_limit
        self.log_bytes = self.sample_bytes = self.sample_count = 0
        self.truncated = False
        self.tail = self.pending = b""
        self.discard_line = False
        self.metrics = None
        self.mms_paths = set()
        self.zero_summary = False
        self.samples = deque(maxlen=120)
        self.parse_errors = []

    def _error(self, message):
        if len(self.parse_errors) < 10:
            self.parse_errors.append(message)

    def feed(self, data):
        keep = max(0, self.log_limit - self.log_bytes)
        self.log.write(data[:keep]); self.log.flush()
        self.log_bytes += min(keep, len(data))
        self.truncated |= len(data) > keep
        self.tail = (self.tail + data)[-self.tail_limit:]
        for part in data.splitlines(keepends=True):
            ended = part.endswith(b"\n")
            if not self.discard_line:
                if len(self.pending) + len(part) > 65536:
                    self.pending = b""; self.discard_line = True
                else:
                    self.pending += part
            if ended:
                line = None if self.discard_line else self.pending.decode(errors="replace")
                # Consume before parsing: SIGTERM can interrupt evidence writes.
                # Final cleanup must never replay an already consumed sample.
                self.pending = b""; self.discard_line = False
                if line is not None:
                    self._line(line)

    def _line(self, line):
        if re.search(r"Totals: \d+ passed, 0 failed, 0 skipped, 0 blacklisted", line):
            self.zero_summary = True
        mms = re.search(r"IEC61850_ACCEPTANCE (reports->IEC104|IEC104->Server):", line)
        if mms:
            self.mms_paths.add(mms[1])
        found = re.search(r"(?:IEC61850_ACCEPTANCE|ACCEPTANCE|SOAK_SAMPLE) (\{[^\n]+\})", line)
        if not found:
            return
        try:
            record = json.loads(found[1])
            if not isinstance(record, dict):
                raise ValueError("Expected object")
        except (ValueError, TypeError) as error:
            self._error(f"Invalid acceptance evidence: {error}")
            return
        if "SOAK_SAMPLE " not in line[:found.end()]:
            self.metrics = record
            return
        self.sample_count += 1
        self.samples.append(record)
        data = (json.dumps(record, ensure_ascii=False, separators=(",", ":")) + "\n").encode()
        if self.samples_file and self.sample_bytes + len(data) <= self.sample_limit:
            self.samples_file.write(data); self.samples_file.flush(); self.sample_bytes += len(data)
        else:
            self._error("Resource sample file exceeded its byte limit")

    def finish(self):
        line = self.pending.decode(errors="replace") if self.pending and not self.discard_line else None
        self.pending = b""
        if line is not None:
            self._line(line)

    def close(self):
        self.finish()
        self.log.close()
        if self.samples_file:
            self.samples_file.close()


def stream_process(command, timeout, transcript):
    process = None
    try:
        process = subprocess.Popen(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        deadline = time.monotonic() + timeout
        with selectors.DefaultSelector() as selected:
            selected.register(process.stdout, selectors.EVENT_READ)
            while selected.get_map():
                remaining = deadline - time.monotonic()
                if remaining <= 0:
                    raise subprocess.TimeoutExpired(command, timeout)
                for key, _ in selected.select(min(1, remaining)):
                    data = os.read(key.fd, 65536)
                    if data:
                        transcript.feed(data)
                    else:
                        selected.unregister(key.fileobj)
            code = process.wait(timeout=max(0, deadline - time.monotonic()))
            transcript.finish()
            return code
    finally:
        if process is not None:
            if process.poll() is None:
                process.kill()
                process.wait(timeout=5)
            process.stdout.close()


def clean_owned_containers(docker, names):
    errors = []
    for name in names:
        try:
            removed = subprocess.run(docker + ["rm", "--force", name], timeout=20,
                                     stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
            if removed.returncode and b"No such container" not in removed.stdout and b"No such object" not in removed.stdout:
                errors.append(f"{name}: {removed.stdout[-4096:].decode(errors='replace')}")
        except (OSError, subprocess.TimeoutExpired, KeyboardInterrupt) as error:
            errors.append(f"{name}: {error}")
    return errors


def completion(transcript, returncode, suite, requested):
    passed = returncode == 0 and transcript.zero_summary and not transcript.parse_errors
    if suite == "iec61850":
        return bool(passed and MMS_ACCEPTANCE_PATHS.issubset(transcript.mms_paths)), False
    passed = passed and transcript.metrics is not None
    metrics = transcript.metrics or {}
    seconds = metrics.get("continuousSeconds")
    finite_seconds = isinstance(seconds, (int, float)) and not isinstance(seconds, bool) and math.isfinite(seconds)
    if suite == "iec104" and requested:
        gap, bound = metrics.get("maximumVerificationGapMs"), metrics.get("verificationGapLimitMs")
        bounded_gap = all(isinstance(value, (int, float)) and not isinstance(value, bool)
                          and math.isfinite(value) for value in (gap, bound))
        bounded_gap = bounded_gap and 0 <= gap <= bound <= 90000 and bound > 0
        passed = bool(passed and metrics.get("continuityVerified") is True and finite_seconds
                      and bounded_gap and seconds >= requested and metrics.get("requestedDurationSeconds") == requested)
    completed = bool(passed and suite == "iec104" and requested >= 604800
                     and metrics.get("continuityVerified") is True and finite_seconds and seconds >= 604800)
    return passed, completed


def save_report(path, result):
    # Replace only the report for this run; a partially written JSON is never evidence.
    temporary = path.with_name(path.name + "." + result["runId"] + ".tmp")
    temporary.write_text(json.dumps(result, indent=2, ensure_ascii=False) + "\n")
    temporary.replace(path)


def run(args):
    args.output.mkdir(parents=True, exist_ok=True)
    run_id = uuid.uuid4().hex
    names = ["powercomm-acceptance-" + run_id + suffix for suffix in ("-probe", "-test")]
    docker = (["sudo", "-n"] if args.sudo else []) + ["docker"]
    result = {"runId": run_id, "state": "running", "startedAt": datetime.now(timezone.utc).isoformat(),
              "suite": args.suite, "image": args.image, "rounds": args.rounds,
              "requestedDurationSeconds": args.duration_seconds, "intervalMs": args.interval_ms,
              "passed": False, "completed168Hours": False, "physicalIed": False,
              "physicalPowerCut": False, "osReboot": False,
              "host": {"machine": platform.machine(), "kernel": platform.release()},
              "limits": {"cpus": 2, "memoryMiB": 512, "pids": 128}}
    report = args.output / "report.json"
    save_report(report, result)
    test = Transcript(args.output / f"{args.suite}.log", args.output / "samples.jsonl")
    probe = Transcript(args.output / "runtime-probe.log", log_limit=1024 * 1024)
    started = time.monotonic()
    attempted = []
    try:
        timeout = args.duration_seconds + args.rounds * max(12, args.interval_ms / 1000) + 180
        if timeout * 1000 > 2147483647:
            raise ValueError("Requested QtTest timeout exceeds its signed millisecond range")
        image = json.loads(subprocess.check_output(docker + ["image", "inspect", args.image], timeout=20))[0]
        result.update(imageId=image["Id"], architecture=image["Architecture"],
                      packageSha256=hashlib.sha256(args.package.read_bytes()).hexdigest())
        (ROOT / ".build").mkdir(exist_ok=True)
        with tempfile.TemporaryDirectory(prefix="docker-acceptance-", dir=ROOT / ".build") as temporary:
            temp = Path(temporary); package = temp / "delivery"; package.mkdir()
            extract_package(args.package.resolve(), package)
            result["manifest"] = verify_package(package)
            support = temp / "acceptance"; support.mkdir()
            harness = args.build_dir.resolve() / f"tests/forward/powercommforwarder_{args.suite}_acceptance"
            shutil.copy2(harness, support / "protocol-acceptance")
            if args.suite == "iec61850":
                shutil.copy2(ROOT / "tests/forward/data/iec61850_minimal.scd", support / "minimal.scd")
            libraries = subprocess.check_output(["ldd", str(harness)], text=True, timeout=20)
            match = re.search(r"libQt6Test\.so\.6 => (\S+)", libraries)
            if not match:
                raise RuntimeError("Acceptance harness must resolve its QtTest dependency")
            shutil.copy2(Path(match[1]).resolve(), support / "libQt6Test.so.6")
            base = docker + ["run", "--rm", "--pull=never", "--network=none", "--read-only",
                "--cap-drop=ALL", "--security-opt=no-new-privileges", "--pids-limit=128",
                "--memory=512m", "--cpus=2", "--env", "LANG=C.UTF-8", "--user", f"{os.getuid()}:{os.getgid()}",
                "--tmpfs", "/tmp:rw,nosuid,nodev,size=128m,mode=1777",
                "--mount", f"type=bind,src={package},dst=/delivery,readonly",
                "--mount", f"type=bind,src={support},dst=/acceptance,readonly"]
            try:
                attempted.append(names[0])
                if stream_process(base + ["--name", names[0], image["Id"], "/delivery/bin/powercomm-launch", "--runtime-probe"], 30, probe):
                    raise RuntimeError("Packaged runtime probe failed")
                attempted.append(names[1])
                result["exitCode"] = stream_process(base + ["--name", names[1], "--env", "LD_LIBRARY_PATH=/delivery/lib:/acceptance",
                    "--env", "QT_PLUGIN_PATH=/delivery/plugins", "--env", f"QTEST_FUNCTION_TIMEOUT={int(timeout*1000)}",
                    "--env", "FORWARDER_ACCEPTANCE_DAEMON=/delivery/bin/powercomm-launch",
                    "--env", "FORWARDER_ACCEPTANCE_WEB=/delivery/web", "--env", f"FORWARDER_ACCEPTANCE_ROUNDS={args.rounds}",
                    "--env", f"FORWARDER_ACCEPTANCE_DURATION_SECONDS={args.duration_seconds}",
                    "--env", f"FORWARDER_ACCEPTANCE_INTERVAL_MS={args.interval_ms}", "--env", "FORWARDER_ACCEPTANCE_SCD=/acceptance/minimal.scd",
                    image["Id"], "/acceptance/protocol-acceptance"], timeout, test)
            finally:
                # Stop owned containers before their temporary bind sources are removed.
                errors = clean_owned_containers(docker, attempted)
                if errors:
                    result["cleanupErrors"] = errors
            result["passed"], result["completed168Hours"] = completion(test, result["exitCode"], args.suite, args.duration_seconds)
            if result.get("cleanupErrors"):
                result.update(passed=False, completed168Hours=False)
            if not result["passed"]:
                result["failure"] = "Acceptance evidence, exit status or owned-container cleanup failed"
    except AcceptanceCancelled as error:
        result.update(passed=False, completed168Hours=False, failure=f"acceptance interrupted by {error}")
    except KeyboardInterrupt:
        result.update(passed=False, completed168Hours=False, failure="acceptance interrupted")
    except subprocess.TimeoutExpired:
        result["failure"] = "acceptance timeout"
    except Exception as error:
        result["failure"] = str(error)
    finally:
        test.close(); probe.close()
        result.update(state="finished" if result["passed"] else "failed", elapsedSeconds=round(time.monotonic() - started, 3),
                      metrics=test.metrics, sampleCount=test.sample_count, samples=list(test.samples),
                      verifiedMmsPaths=sorted(test.mms_paths),
                      samplesFile="samples.jsonl", sampleBytes=test.sample_bytes,
                      logTruncated=test.truncated, logBytes=test.log_bytes, evidenceErrors=test.parse_errors)
        save_report(report, result)
    print(json.dumps({k: v for k, v in result.items() if k not in ("manifest", "samples")}, indent=2, ensure_ascii=False))
    if not result["passed"]:
        print(test.tail.decode(errors="replace"))
    return 0 if result["passed"] else 1


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--package", type=Path, required=True)
    parser.add_argument("--build-dir", type=Path, default=ROOT / ".build/linux")
    parser.add_argument("--output", type=Path, default=ROOT / ".build/acceptance-results")
    parser.add_argument("--image", default="ubuntu:24.04")
    parser.add_argument("--rounds", type=int, default=5)
    parser.add_argument("--suite", choices=("iec104", "iec61850"), default="iec104")
    parser.add_argument("--duration-seconds", type=int, default=0, help="Sustain one daemon and 200-point workload (604800 = 168 h)")
    parser.add_argument("--interval-ms", type=int, default=1000)
    parser.add_argument("--sudo", action="store_true")
    args = parser.parse_args()
    if not 5 <= args.rounds <= 1000000:
        parser.error("rounds must be between 5 and 1000000")
    if not 0 <= args.duration_seconds <= 604800:
        parser.error("duration-seconds must be between 0 and 604800")
    if not 100 <= args.interval_ms <= 60000:
        parser.error("interval-ms must be between 100 and 60000")
    if args.suite != "iec104" and args.duration_seconds:
        parser.error("duration workload is supported by the iec104 suite")
    previous = signal.signal(signal.SIGTERM, cancel_acceptance)
    try:
        return run(args)
    finally:
        signal.signal(signal.SIGTERM, previous)


if __name__ == "__main__":
    raise SystemExit(main())
