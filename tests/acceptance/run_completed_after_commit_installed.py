#!/usr/bin/env python3
"""Supplement installed acceptance with the existing original-Completed branch.

Installs only auxiliary/combined. It never replaces a task, retries an unknown
write, modifies the scenario or changes product/fixture code.
"""
import argparse
from datetime import datetime, timezone
import hashlib
import json
import os
from pathlib import Path
import shutil
import signal
import subprocess
import sys
import tarfile
import tempfile
import time

ROOT = Path(__file__).resolve().parents[2]
sys.dont_write_bytecode = True
sys.path.insert(0, str(ROOT / "packaging/product"))
import package as delivery_package


def sha(path):
    with Path(path).open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def hashes(paths):
    return {str(path): sha(path) for path in sorted(set(paths)) if path.is_file()}


def group_members(group):
    result = []
    for process in Path("/proc").iterdir():
        if not process.name.isdigit():
            continue
        try:
            if os.getpgid(int(process.name)) == group:
                result.append(int(process.name))
        except ProcessLookupError:
            pass
    return sorted(result)


def main():
    os.umask(0o077)
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--baseline", type=Path, required=True, help="Explicit frozen candidate archive and manifest baseline")
    parser.add_argument("--build-dir", type=Path, default=ROOT / ".build/linux")
    parser.add_argument("--browser", default="/usr/bin/google-chrome")
    parser.add_argument("--output-dir", type=Path, required=True, help="New protected evidence directory; prior task/fault evidence cannot be overwritten")
    args = parser.parse_args()
    baseline = json.loads(args.baseline.read_text())
    archive, build, output = Path(baseline["package"]).resolve(), args.build_dir.resolve(), args.output_dir.resolve()
    if output.exists():
        raise RuntimeError("Use a fresh protected output directory; prior task/fault evidence cannot be overwritten")
    if sha(archive) != baseline["sha256"]:
        raise RuntimeError("Candidate archive differs from the frozen baseline")
    with tarfile.open(archive, "r:gz") as package:
        raw_manifest = package.extractfile("manifest.json").read()
    manifest = json.loads(raw_manifest)
    if hashlib.sha256(raw_manifest).hexdigest() != baseline["manifestSha256"] or manifest["releaseEligible"] is not False:
        raise RuntimeError("Candidate manifest or development eligibility differs from the frozen baseline")
    output.mkdir(parents=True, mode=0o700)
    artifact_dir = output / "artifacts"
    artifact_dir.mkdir(mode=0o700)
    work = Path(tempfile.mkdtemp(prefix="pc-completed-installed-"))
    clean_env = {name: value for name, value in os.environ.items()
                 if not name.startswith("POWERCOMM") and name not in {"MYSQL_PWD", "NOTIFY_SOCKET", "LD_LIBRARY_PATH", "QT_PLUGIN_PATH"}}
    tool_paths = [Path(__file__).resolve(), args.baseline.resolve(),
        ROOT / "tests/acceptance/run_minimal_loop.py", ROOT / "tests/support/installed_runtime.py", ROOT / "tests/support/mysql_commit_proxy.py",
        ROOT / "tests/integration/minimal_loop_fixture.cpp"]
    tool_paths += list((ROOT / "tests/e2e").glob("*.cjs"))
    tool_paths += [ROOT / "tests/e2e/package-lock.json"]
    tool_paths += [ROOT / "packaging/product" / name for name in ("deploy.py", "package.py", "runtime.py")]
    branch_paths = [ROOT / "server/app/src" / name for name in
                    ("EquipmentScopeHttpApi.cpp", "PublicationReconciliation.cpp", "ForwardIngress.cpp", "Application.cpp")]
    tool_paths += branch_paths
    fixture = build / "tests/integration/powercommscada_minimal_loop_fixture"
    if not fixture.is_file():
        shutil.rmtree(work)
        raise RuntimeError("Build the existing minimal-loop fixture before this separate acceptance")
    tool_paths.append(fixture)
    before = hashes(tool_paths)
    report = {"schemaVersion": 1, "purpose": "installed-original-completed-center-reconstruction-after-commit",
              "startedAtUtc": datetime.now(timezone.utc).isoformat(), "complete": False, "passed": False,
              "releaseEligible": False, "package": str(archive), "packageSha256": baseline["sha256"],
              "sourceManifestSha256": baseline["manifestSha256"], "packageId": manifest["packageId"],
              "sources": manifest["sources"], "compatibility": manifest["compatibility"],
              "inputSha256Before": before, "checks": [], "originalTaskId": "loop-publication-2",
              "activationEvidence": {"kind": "executed-existing-after-commit-scenario-and-fixed-Completed-branch-source",
                  "independentActivateWireCountAvailable": False, "constantReportFieldIsNotIndependentWireProof": True,
                  "branchSourceSha256": hashes(branch_paths),
                  "compositionRoot": "Application.cpp EquipmentScopeHttpApi recoverInstallation callback"}}
    result = output / "result.json"
    observed_groups = []

    def flush():
        result.write_text(json.dumps(report, ensure_ascii=False, indent=2) + "\n")
        result.chmod(0o600)

    def run(label, command, *, environment=None, timeout=120, json_stdout=False, check=True):
        log = output / (label + ".log")
        stdout_path = output / (label + ".stdout.json") if json_stdout else None
        entry = {"label": label, "command": [str(value) for value in command], "log": log.name}
        with log.open("w") as stderr:
            log.chmod(0o600)
            stdout = stdout_path.open("w") if stdout_path else stderr
            try:
                if stdout_path:
                    stdout_path.chmod(0o600)
                process = subprocess.Popen([str(value) for value in command], cwd=ROOT,
                    env=environment or clean_env, stdin=subprocess.DEVNULL, stdout=stdout,
                    stderr=stderr if stdout_path else subprocess.STDOUT, start_new_session=True)
                entry["processGroup"] = process.pid
                observed_groups.append(process.pid)
                try:
                    entry["exitCode"] = process.wait(timeout=timeout)
                except subprocess.TimeoutExpired:
                    os.killpg(process.pid, signal.SIGINT)
                    try:
                        process.wait(timeout=30)
                    except subprocess.TimeoutExpired:
                        os.killpg(process.pid, signal.SIGKILL)
                        process.wait(timeout=10)
                    entry.update(exitCode=124, timedOut=True)
                deadline = time.monotonic() + 5
                while time.monotonic() < deadline and group_members(process.pid):
                    time.sleep(0.1)
                entry["remainingGroupProcessIds"] = group_members(process.pid)
                if entry["remainingGroupProcessIds"]:
                    entry["processCleanupUncertain"] = True
            finally:
                if stdout_path:
                    stdout.close()
        entry["logSha256"] = sha(log)
        if stdout_path:
            entry.update(stdoutLog=stdout_path.name, stdoutSha256=sha(stdout_path))
        report["checks"].append(entry)
        flush()
        if check and (entry["exitCode"] or entry.get("processCleanupUncertain")):
            raise RuntimeError(label + " failed or left a process group; preserve its original task and logs")
        return json.loads(stdout_path.read_text()) if stdout_path and entry["exitCode"] == 0 else entry

    error, trace = None, None
    installed = None
    runner_succeeded = False
    flush()
    try:
        installed = run("install-auxiliary-combined", [sys.executable, ROOT / "packaging/product/deploy.py", "install",
            "--package", archive, "--scenario", "auxiliary", "--role", "combined", "--mode", "user",
            "--prefix", work / "prefix", "--config-dir", work / "config", "--data-dir", work / "data"],
            timeout=240, json_stdout=True)
        release = (Path(installed["prefix"]) / "current").resolve()
        selected = delivery_package.verify_package(release)
        if selected["sourceManifestSha256"] != baseline["manifestSha256"] or installed["components"] != ["Forward", "Scada"]:
            raise RuntimeError("Installed auxiliary/combined selection differs from the frozen source package")
        controller = release / "share/powercomm/product/deploy.py"
        status = run("installed-status", [sys.executable, controller, "status", "--prefix", installed["prefix"]], json_stdout=True)
        if any(row["processRunning"] or row["processReady"] for row in status["components"].values()):
            raise RuntimeError("Installation unexpectedly started a service")
        report.update(installationDidNotStartServices=True, selectedManifestSha256=sha(release / "manifest.json"))
        paths = {"SCADA": release / "bin/powercomm-scada-launch", "FORWARD": release / "bin/powercomm-launch",
                 "MIGRATE": release / "bin/powercommscada-migrate-mysql", "CAPTURE": release / "bin/powercommscada-package-capture"}
        environment = dict(clean_env, QT_PLUGIN_PATH=str(release / "plugins"),
                           POWERCOMMSCADA_BROWSER=args.browser, NODE_PATH=str(ROOT / "tests/e2e/node_modules"),
                           POWERCOMMSCADA_EQUIPMENT_SCOPE_ARTIFACT_DIR=str(artifact_dir),
                           POWERCOMM_TEST_CLEANUP_EVIDENCE=str(artifact_dir / "cleanup.json"))
        for name, path in paths.items():
            if not path.is_absolute() or not path.is_file() or not os.access(path, os.X_OK):
                raise RuntimeError("Required installed program is unavailable: " + name)
            environment["POWERCOMM_TEST_" + name + "_EXECUTABLE"] = str(path)
        product_paths = list(paths.values()) + [release / "bin/powercommscada-server", release / "bin/powercomm-forwarderd"]
        report["installedProgramSha256"] = hashes(product_paths)
        for path in product_paths:
            name = str(path.relative_to(release))
            if sha(path) != manifest["files"][name]["sha256"]:
                raise RuntimeError("Installed executable differs from candidate manifest: " + name)
        report["fixture"] = {"path": str(fixture), "sha256": sha(fixture), "role": "test-fixture-only"}
        command = [sys.executable, ROOT / "tests/acceptance/run_minimal_loop.py", "--build-dir", build,
                   "--browser", args.browser, "--equipment-scope", "--scope-commit-fault", "after_commit",
                   "--scope-commit-evidence", artifact_dir / "commit-fault.json", "--package-capture", "--only-browser"]
        run("original-completed-after-commit", command, environment=environment, timeout=540)
        proof = json.loads((artifact_dir / "commit-fault.json").read_text())
        browser = json.loads((artifact_dir / "commit-fault-browser.json").read_text())
        cleanup = json.loads((artifact_dir / "cleanup.json").read_text())
        if not (proof["faultFired"] and proof["commitForwarded"] and proof["serverCommitAcknowledged"]
                and proof["acknowledgementDelivered"] is False):
            raise RuntimeError("The selected original COMMIT fault did not actually fire")
        if not (browser["mode"] == "after_commit" and browser["publicationId"] == "loop-publication-2"
                and browser["centerRecovered"]["runtimeReady"] is True
                and browser["afterProcessRestart"]["runtimeReady"] is True
                and browser["afterProcessRestart"]["revisionId"] == "loop-revision-2"
                and browser["taskStatusAfterProcessRestart"] == "completed"):
            raise RuntimeError("Original Completed center reconstruction or kill/start verification is incomplete")
        if not all(cleanup.get(name) is True for name in ("mysqlStopped", "ephemeralDataAndSecretsDeleted", "cleanupCompleted")):
            raise RuntimeError("The separate real MySQL/runner cleanup is incomplete")
        report.update(originalCompletedReconstructionPassed=True, explicitCenterKillStartPassed=True,
                      originalPublicationPreserved=True, commitFault=proof, browserEvidence=browser, runnerCleanup=cleanup)
        runner_succeeded = True
    except BaseException as caught:
        error, trace = caught, caught.__traceback__
        report["failureType"] = type(caught).__name__
    finally:
        try:
            deployment_stopped = installed is None
            if installed is not None:
                release = (Path(installed["prefix"]) / "current").resolve()
                stopped = run("installed-stop", [sys.executable, release / "share/powercomm/product/deploy.py", "stop",
                    "--prefix", installed["prefix"]], json_stdout=True, check=False)
                deployment_stopped = "components" in stopped and all(not row["processRunning"] for row in stopped["components"].values())
            remaining_groups = {str(group): members for group in observed_groups
                                if (members := group_members(group))}
            separate_cleanup = None
            if (artifact_dir / "cleanup.json").is_file():
                separate_cleanup = json.loads((artifact_dir / "cleanup.json").read_text())
            runner_cleanup_confirmed = separate_cleanup is not None and all(
                separate_cleanup.get(name) is True for name in
                ("mysqlStopped", "ephemeralDataAndSecretsDeleted", "cleanupCompleted"))
            # The fixture launches its own services from package launchers;
            # deployment stop cannot account for those independent children.
            # Keep their executable tree available whenever either process
            # observation or the runner's own cleanup receipt is uncertain.
            may_remove_installation = deployment_stopped and runner_cleanup_confirmed and not remaining_groups
            if may_remove_installation:
                shutil.rmtree(work)
            after = hashes(tool_paths)
            unchanged = before == after and sha(archive) == baseline["sha256"]
            artifacts = [{"path": str(path.relative_to(output)), "sha256": sha(path)}
                         for path in sorted(output.rglob("*")) if path.is_file() and path != result]
            cleanup_complete = may_remove_installation and not work.exists()
            complete = runner_succeeded and unchanged and cleanup_complete and error is None
            report.update(inputSha256After=after, inputsUnchanged=unchanged,
                          installationAndDataDirectoryRemoved=not work.exists(), cleanupCompleted=cleanup_complete,
                          observedProcessGroupIds=observed_groups, remainingProcessGroups=remaining_groups,
                          runnerCleanupReceiptConfirmed=runner_cleanup_confirmed,
                          artifacts=artifacts, passed=complete, complete=complete,
                          finishedAtUtc=datetime.now(timezone.utc).isoformat())
            if work.exists():
                report["preservedInstallationWorkDirectory"] = str(work)
            flush()
        except BaseException as closing_error:
            if error is None:
                error, trace = closing_error, closing_error.__traceback__
    if error is not None:
        raise error.with_traceback(trace)
    if not report.get("complete"):
        raise RuntimeError("Supplemental original-Completed acceptance is incomplete")
    print("Supplemental installed evidence: " + str(result), flush=True)


if __name__ == "__main__":
    main()
