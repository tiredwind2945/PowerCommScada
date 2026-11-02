#!/usr/bin/env python3
"""Exercise installation, upgrade and rollback with the packaged service in private directories."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import socket
import subprocess
import sys
import tempfile
import time
from urllib.request import Request, build_opener, ProxyHandler

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "packaging/legacy/forward-v1"))
from deploy import deploy, extract_package, current_release, wait_ready


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--package", type=Path, required=True)
    parser.add_argument("--output", type=Path, default=ROOT / ".build/acceptance-results/delivery.json")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="forwarder-delivery-") as temporary:
        root = Path(temporary); prefix = root / "install"; data = root / "state"
        first = root / "first"; first.mkdir(); extract_package(args.package, first)
        second = root / "second"; shutil.copytree(first, second)
        # Synthetic identities only exercise a version switch; runtime files are the exact package.
        for directory, identity in [(first, "acceptance-a"), (second, "acceptance-b")]:
            manifest = json.loads((directory / "manifest.json").read_text())
            manifest["packageId"] = identity
            (directory / "manifest.json").write_text(json.dumps(manifest))
        with socket.socket() as probe:
            probe.bind(("127.0.0.1", 0)); port = probe.getsockname()[1]
        base = f"http://127.0.0.1:{port}/api/v1"
        opener = build_opener(ProxyHandler({}))
        def api(path, method="GET", body=None):
            token = (data / "management.token").read_text().strip()
            req = Request(base+path, data=None if body is None else json.dumps(body).encode(), method=method,
                          headers={"Authorization": "Bearer "+token, "Content-Type": "application/json"})
            with opener.open(req, timeout=5) as response:
                return json.load(response)["data"]
        def save():
            config = api("/config")
            return api("/config/draft", "PUT", {"expectedRevision":config["draftRevision"],"project":config["project"]})
        class ProcessController:
            process = None
            log = None
            def start(self):
                release = current_release(prefix)
                self.log = (root / "process.log").open("ab")
                self.process = subprocess.Popen([str(release / "bin/powercomm-launch"),
                    "--management-port", str(port), "--data-dir", str(data), "--web-root", str(release / "web")],
                    stdin=subprocess.DEVNULL, stdout=self.log, stderr=subprocess.STDOUT)
            def stop(self):
                if self.process:
                    self.process.terminate()
                    try: code = self.process.wait(timeout=20)
                    except subprocess.TimeoutExpired:
                        self.process.kill();self.process.wait();raise
                    self.process = None
                    if code != 0: raise RuntimeError(f"Packaged daemon exited with {code}")
                if self.log: self.log.close();self.log=None
        controller = ProcessController()
        healthy = lambda: wait_ready(base+"/health/ready", timeout=10)
        try:
            install = deploy("install", prefix, data, first)
            assert not install["serviceStarted"]
            controller.start();healthy()
            revision = save()["draftRevision"]
            api("/config/validate", "POST", {"revision":revision})
            operation = api("/config/apply", "POST", {"revision":revision,"expectedActiveRevision":None})
            deadline = time.monotonic()+10
            while api("/operations/"+operation["operationId"])["state"] == "running":
                if time.monotonic()>deadline: raise RuntimeError("Apply timed out")
                time.sleep(.05)
            assert api("/config")["activeRevision"] == revision
            deploy("upgrade", prefix, data, second, controller, healthy)
            assert current_release(prefix).name == "acceptance-b"
            assert api("/config")["activeRevision"] == revision
            assert save()["draftRevision"] != revision
            deploy("rollback", prefix, data, controller=controller, health=healthy)
            assert current_release(prefix).name == "acceptance-a"
            assert api("/config")["draftRevision"] == revision
            def rejected_health():
                healthy()
                if current_release(prefix).name == "acceptance-b":
                    save()
                    raise RuntimeError("injected new-release readiness failure")
            try: deploy("upgrade", prefix, data, second, controller, rejected_health)
            except RuntimeError as error:
                if "injected" not in str(error): raise
            else: raise AssertionError("Failed upgrade unexpectedly succeeded")
            assert current_release(prefix).name == "acceptance-a"
            assert api("/config")["draftRevision"] == revision
            assert api("/config")["activeRevision"] == revision
            assert not (prefix / "pending-upgrade.json").exists()
            result = {"passed":True,"packageSha256":hashlib.sha256(args.package.read_bytes()).hexdigest(),
                "actualPackagedProcesses":True,"syntheticReleaseIdentities":True,"systemd":False,
                "checks":["offline install","upgrade keeps active revision","rollback restores prior database",
                          "readiness failure restores executable and database","graceful exit"]}
        finally:
            controller.stop()
        args.output.parent.mkdir(parents=True, exist_ok=True)
        args.output.write_text(json.dumps(result, indent=2)+"\n")
        print(json.dumps(result, indent=2))

if __name__ == "__main__":
    raise SystemExit(main())
