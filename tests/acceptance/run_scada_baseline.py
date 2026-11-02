#!/usr/bin/env python3
"""Run the current SCADA joint development baseline using disposable databases.

Build the unified product first. Every database runner creates its own new loopback
MySQL instance; no existing database or field device is selected by this tool.
This is a development baseline, not a capacity or production release verdict.
"""
import argparse
from datetime import datetime, timezone
import hashlib
import json
import os
from pathlib import Path
import signal
import subprocess
import sys
import tempfile

from report_ctest_skips import skip_evidence

ROOT = Path(__file__).resolve().parents[2]


def product_artifacts(args):
    candidates = [Path(args.build_dir) / "server/app/powercommscada-server",
                  Path(args.build_dir) / "server/tools/package-capture/powercommscada-package-capture",
                  Path(args.build_dir) / "server/forward/powercomm-forwarderd"]
    result = {}
    for candidate in candidates:
        if not candidate.is_file():
            raise RuntimeError(f"Build the product executable first: {candidate}")
        digest = hashlib.sha256()
        with candidate.open("rb") as source:
            for chunk in iter(lambda: source.read(1024 * 1024), b""):
                digest.update(chunk)
        result[str(candidate.resolve())] = digest.hexdigest()
    return result


def commands(args):
    python = sys.executable
    build = str(Path(args.build_dir).resolve())
    browser = ["--browser", args.browser]
    def runner(name, *extra):
        return [python, str(ROOT / "tests/acceptance" / name), "--build-dir", build, *extra]
    return [
        ("web", ["npm", "--prefix", "web", "test"], 120),
        ("forward-web", ["npm", "--prefix", "web", "run", "test:forward"], 120),
        ("forward-sites", ["npm", "--prefix", "web", "run", "test:sites"], 120),
        ("ctest", ["ctest", "--test-dir", build, "--parallel", "3", "--verbose"], 600),
        ("identity-audit", runner("run_identity_administration_mysql.py"), 240),
        ("equipment", runner("run_equipment_mysql.py"), 180),
        ("forwarding", runner("run_forwarding_mysql.py"), 180),
        ("screens", runner("run_screen_scene_mysql.py"), 180),
        ("screen-status", runner("run_screen_scene_mysql.py", "--status-only"), 180),
        ("control-repository", runner("run_control_mysql.py"), 180),
        ("alarm", runner("run_alarm_rule_mysql.py", "--runtime-test", "--recovery-test", "--anchor-test"), 300),
        ("event-history", runner("run_event_history_mysql.py"), 180),
        ("runtime-catalog", runner("run_runtime_catalog_mysql.py"), 180),
        # Instance live restore remains a separately gated capability. This
        # baseline checks the current-schema snapshot/export, not old restore
        # transaction fixtures whose target schema is intentionally narrower.
        ("package-snapshot", runner("run_package_snapshot_mysql.py", "--capture-only"), 240),
        ("soe", runner("run_forward_event_delivery_mysql.py"), 180),
        ("joint-browser", runner("run_minimal_loop.py", *browser, "--cad", "--equipment", "--forwarding", "--alarms", "--reconcile", "--package-capture"), 300),
        ("control-browser", runner("run_control_loop.py", *browser), 300),
        ("diagnostics-browser", runner("run_point_diagnostics_loop.py", *browser), 300),
        ("mms", [python, str(ROOT / "tests/acceptance/run_managed_iec61850.py"), "--scada-build-dir", build], 300),
    ]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", default=str(ROOT / ".build/linux"))
    parser.add_argument("--browser", default="/usr/bin/google-chrome")
    parser.add_argument("--output-dir", help="A new directory for logs and the result manifest")
    parser.add_argument("--plan", action="store_true", help="Print the command matrix without starting tests")
    args = parser.parse_args()
    matrix = commands(args)
    if args.plan:
        print(json.dumps([{"check": name, "command": command, "timeoutSeconds": timeout}
                          for name, command, timeout in matrix], ensure_ascii=False, indent=2))
        return 0
    output = Path(args.output_dir).resolve() if args.output_dir else Path(tempfile.mkdtemp(prefix="powercommscada-baseline-"))
    if args.output_dir:
        output.mkdir(parents=True, exist_ok=False)
    env = {key: value for key, value in os.environ.items()
           if key != "MYSQL_PWD" and not key.startswith("POWERCOMMSCADA_")}
    commit = subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=ROOT, text=True).strip()
    diff = subprocess.check_output(["git", "diff", "HEAD", "--binary"], cwd=ROOT)
    untracked = subprocess.check_output(["git", "ls-files", "--others", "--exclude-standard", "-z"], cwd=ROOT)
    untracked_hashes = {}
    for relative in untracked.decode().split("\0"):
        if not relative:
            continue
        source = ROOT / relative
        content = os.readlink(source).encode() if source.is_symlink() else source.read_bytes()
        untracked_hashes[relative] = hashlib.sha256(content).hexdigest()
    report = {"schemaVersion": 1, "sourceCommit": commit,
              "sourceDirty": bool(diff or untracked),
              "trackedDiffSha256": hashlib.sha256(diff).hexdigest(),
              "untrackedSha256": untracked_hashes,
              "productionArtifactsSha256": product_artifacts(args),
              "startedAtUtc": datetime.now(timezone.utc).isoformat(),
              "purpose": "joint-development-baseline", "checks": [], "passed": False}
    summary = output / "result.json"
    for name, command, timeout in matrix:
        print(f"Running {name}; log: {output / (name + '.log')}", flush=True)
        entry = {"check": name, "command": command, "log": name + ".log"}
        with (output / entry["log"]).open("w") as log:
            try:
                process = subprocess.Popen(command, cwd=ROOT, env=env, stdout=log,
                                           stderr=subprocess.STDOUT, start_new_session=True)
                entry["exitCode"] = process.wait(timeout=timeout)
            except subprocess.TimeoutExpired:
                # Let Python runners execute their finally/SHUTDOWN cleanup;
                # isolate the process group so no unrelated service is signaled.
                os.killpg(process.pid, signal.SIGINT)
                try:
                    process.wait(timeout=20)
                except subprocess.TimeoutExpired:
                    os.killpg(process.pid, signal.SIGKILL)
                    process.wait(timeout=10)
                entry.update(exitCode=124, timedOut=True)
        entry["environmentSkips"] = skip_evidence((output / entry["log"]).read_text())
        report["checks"].append(entry)
        summary.write_text(json.dumps(report, ensure_ascii=False, indent=2) + "\n")
        if entry["exitCode"]:
            print(f"FAILED: {name}; see {output / entry['log']}", file=sys.stderr)
            return 1
    if product_artifacts(args) != report["productionArtifactsSha256"]:
        report["invalidated"] = "Production executables changed during the baseline"
        summary.write_text(json.dumps(report, ensure_ascii=False, indent=2) + "\n")
        print("FAILED: production executables changed; start a new baseline", file=sys.stderr)
        return 1
    skips = [name for name in report["checks"] if name["environmentSkips"]]
    report.update(passed=True, environmentValidationComplete=not skips,
                  result="passed-with-environment-skips" if skips else "passed",
                  finishedAtUtc=datetime.now(timezone.utc).isoformat())
    summary.write_text(json.dumps(report, ensure_ascii=False, indent=2) + "\n")
    print(f"PASS: all {len(matrix)} development commands; environment validation "
          f"{'incomplete (skips recorded)' if skips else 'complete'}; report: {summary}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
