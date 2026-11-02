#!/usr/bin/env python3
"""Run real systemd lifecycle and package upgrade acceptance in an isolated service.
Requires explicit --run-systemd and root. Never reuses an existing unit or installation.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import signal
import select
import pwd
import socket
import subprocess
import sys
import tempfile
import time
import uuid
from urllib.request import Request, build_opener, ProxyHandler
ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "packaging/legacy/forward-v1"))
from deploy import deploy, extract_package, current_release, wait_ready, SystemdController


def command(*args):
    return subprocess.check_output(args, text=True, stderr=subprocess.STDOUT).strip()


def until(read, accepts, timeout=50):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        value = read()
        if accepts(value):
            return value
        time.sleep(.2)
    raise RuntimeError(f"Timed out; last state: {value}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--package", type=Path, required=True)
    parser.add_argument("--run-systemd", action="store_true")
    parser.add_argument("--managed-fixture",type=Path,default=ROOT/".build/linux/tests/forward/powercommforwarder_managed_systemd_fixture")
    parser.add_argument("--output", type=Path, default=ROOT / ".build/acceptance-results/systemd.json")
    args = parser.parse_args()
    if not args.run_systemd or os.geteuid() != 0:
        parser.error("Root and --run-systemd are required")
    if Path("/proc/1/comm").read_text().strip() != "systemd":
        parser.error("PID 1 must be real systemd")
    name = "pcf-acceptance-" + uuid.uuid4().hex[:12]
    unit = name + ".service"
    unit_path = Path("/etc/systemd/system") / unit
    prefix = Path("/opt") / name
    data = Path("/var/lib") / name
    assert not prefix.exists() and not data.exists() and not unit_path.exists()
    with socket.socket() as reservation:
        reservation.bind(("127.0.0.1",0)); port = reservation.getsockname()[1]
    base = f"http://127.0.0.1:{port}/api/v1"
    opener = build_opener(ProxyHandler({}))
    controller = SystemdController(unit)
    healthy = lambda: wait_ready(base+"/health/ready",timeout=15)
    def property_value(key):
        return command("systemctl","show",unit,"--property="+key,"--value")
    def api(path,method="GET",body=None):
        token = (data / "management.token").read_text().strip()
        request = Request(base+path,method=method,
            data=None if body is None else json.dumps(body).encode(),
            headers={"Authorization":"Bearer "+token,"Content-Type":"application/json"})
        with opener.open(request,timeout=5) as response:
            return json.load(response)["data"]
    result = {"passed":False,"systemd":True,"unit":unit,"checks":[],
              "packageSha256":hashlib.sha256(args.package.read_bytes()).hexdigest(),
              "syntheticReleaseIdentities":True,"hostRebooted":False}
    args.output.parent.mkdir(parents=True,exist_ok=True)
    user_created = False
    source = None
    try:
        with tempfile.TemporaryDirectory(prefix="pcf-systemd-package-") as temp:
            first = Path(temp)/"first"; first.mkdir();extract_package(args.package,first)
            second = Path(temp)/"second";shutil.copytree(first,second)
            bad = Path(temp)/"bad";shutil.copytree(first,bad)
            (bad/"bin/powercomm-launch").write_text("#!/bin/sh\nexit 42\n")
            for directory, identity in [(first,"acceptance-a"),(second,"acceptance-b"),(bad,"acceptance-bad")]:
                manifest = json.loads((directory/"manifest.json").read_text())
                manifest["packageId"] = identity
                if directory == bad:
                    manifest["files"]["bin/powercomm-launch"]["sha256"] = hashlib.sha256((bad/"bin/powercomm-launch").read_bytes()).hexdigest()
                    manifest["files"]["bin/powercomm-launch"]["size"] = (bad/"bin/powercomm-launch").stat().st_size
                (directory/"manifest.json").write_text(json.dumps(manifest))
            deploy("install",prefix,data,first)
            prefix.chmod(0o755)
            command("useradd","--system","--user-group","--no-create-home","--shell","/usr/sbin/nologin",name)
            user_created = True
            text = (first/"share/powercomm/packaging/powercomm-forwarder.service").read_text()
            text = text.replace("/opt/powercomm",str(prefix)).replace("/var/lib/powercomm",str(data))
            text = text.replace("User=powercomm", "User="+name).replace("Group=powercomm", "Group="+name)
            text = text.replace("StateDirectory=powercomm", "StateDirectory="+name).replace("RuntimeDirectory=powercomm","RuntimeDirectory="+name)
            text = text.replace("EnvironmentFile=-/etc/powercomm/forwarder.env", "")
            text = text.replace("Conflicts=powercomm-forwarder-managed.service", "")
            text = text.replace("127.0.0.1:8080",f"127.0.0.1:{port}").replace("MANAGEMENT_PORT=8080",f"MANAGEMENT_PORT={port}")
            unit_path.write_text(text)
            command("systemctl","daemon-reload")
            command("systemctl","enable",unit)
            assert command("systemctl","is-enabled",unit) == "enabled"
            controller.start();healthy()
            assert property_value("ActiveState") == "active"
            assert property_value("Type") == "notify" and int(property_value("WatchdogUSec").rstrip("s")) == 30
            result["checks"].append("installed, enabled at boot, READY and HTTP readiness under real systemd")
            config = api("/config")
            saved = api("/config/draft","PUT",{"expectedRevision":config["draftRevision"],"project":config["project"]})
            revision=saved["draftRevision"]
            api("/config/validate","POST",{"revision":revision})
            operation=api("/config/apply","POST",{"revision":revision,"expectedActiveRevision":None})
            until(lambda:api("/operations/"+operation["operationId"]),lambda x:x["state"]!="running",10)
            assert api("/config")["activeRevision"]==revision
            first_pid=int(property_value("MainPID"));os.kill(first_pid,signal.SIGKILL)
            until(lambda:property_value("MainPID"),lambda x:int(x)>0 and int(x)!=first_pid)
            healthy();assert api("/config")["activeRevision"]==revision
            result["checks"].append("SIGKILL automatic restart and persisted configuration recovery")
            pid=int(property_value("MainPID"));os.kill(pid,signal.SIGSTOP)
            until(lambda:property_value("MainPID"),lambda x:int(x)>0 and int(x)!=pid,55)
            healthy();assert api("/config")["activeRevision"]==revision
            result["checks"].append("real Watchdog timeout restarts an unresponsive main process")
            # Reset only the acceptance fault counter before testing deployment operations.
            command("systemctl","reset-failed",unit)
            deploy("upgrade",prefix,data,second,controller,healthy)
            assert current_release(prefix).name=="acceptance-b"
            assert api("/config")["activeRevision"]==revision
            c=api("/config");api("/config/draft","PUT",{"expectedRevision":c["draftRevision"],"project":c["project"]})
            deploy("rollback",prefix,data,controller=controller,health=healthy)
            assert current_release(prefix).name=="acceptance-a"
            assert api("/config")["draftRevision"]==revision
            result["checks"].append("real systemctl upgrade and rollback restore program plus database")
            command("systemctl","reset-failed",unit)
            try:
                deploy("upgrade",prefix,data,bad,controller,healthy)
            except subprocess.CalledProcessError:
                pass
            else:
                raise AssertionError("Broken new service unexpectedly started")
            healthy();assert current_release(prefix).name=="acceptance-a"
            assert api("/config")["activeRevision"]==revision
            result["checks"].append("actual ExecStart failure restores prior program and database")
            controller.stop()
            assert property_value("ExecMainStatus")=="0"
            result["checks"].append("SIGTERM graceful stop")
            # Exercise the shipped managed unit with real LoadCredential, saved runtime,
            # and an actual IEC104 source while SCADA is deliberately offline.
            snapshot=Path(temp)/"applied.json"
            source=subprocess.Popen([str(args.managed_fixture.resolve()),str(snapshot)],stdout=subprocess.PIPE,stderr=subprocess.PIPE,text=True)
            if not select.select([source.stdout],[],[],10)[0] or source.stdout.readline().strip()!="ready":
                raise RuntimeError("Managed IEC104 fixture failed to start")
            managed_data=data/"managed";managed_data.mkdir(mode=0o700)
            shutil.copy2(snapshot,managed_data/"applied.json")
            account=pwd.getpwnam(name)
            for path in [managed_data,managed_data/"applied.json"]:os.chown(path,account.pw_uid,account.pw_gid)
            command("runuser","-u",name,"--",str(prefix/"current/bin/powercomm-launch"),
                    "--authority-action","migrate-managed","--data-dir",str(managed_data),
                    "--managed-snapshot",str(managed_data/"applied.json"),"--managed-node-id","systemd-node",
                    "--managed-authority-id","scada-systemd-test","--authority-expected-generation","0",
                    "--authority-actor","systemd-acceptance","--authority-reason","Adopt isolated saved fixture")
            key=Path(temp)/"client.key";cert=Path(temp)/"client.crt"
            command("openssl","req","-x509","-newkey","rsa:2048","-nodes","-days","1",
                    "-keyout",str(key),"-out",str(cert),"-subj","/CN=localhost")
            key.chmod(0o600)
            with socket.socket() as reserved:
                reserved.bind(("127.0.0.1",0));offline_port=reserved.getsockname()[1]
            managed=(first/"share/powercomm/packaging/powercomm-forwarder-managed.service").read_text()
            managed=managed.replace("Conflicts=powercomm-forwarder.service", "")
            managed=managed.replace("/opt/powercomm",str(prefix)).replace("/var/lib/powercomm",str(managed_data))
            managed=managed.replace("User=powercomm","User="+name).replace("Group=powercomm","Group="+name)
            managed=managed.replace("StateDirectory=powercomm","StateDirectory="+name).replace("RuntimeDirectory=powercomm","RuntimeDirectory="+name)
            managed=managed.replace("EnvironmentFile=/etc/powercomm/managed.env",
                "Environment=POWERCOMM_SCADA_AUTHORITY_ID=scada-systemd-test\n"
                "Environment=POWERCOMM_NODE_ID=systemd-node\nEnvironment=POWERCOMM_MACHINE_ID=systemd-machine\n"
                f"Environment=POWERCOMM_SCADA_HOST=127.0.0.1\nEnvironment=POWERCOMM_SCADA_PORT={offline_port}\n"
                "Environment=POWERCOMM_SCADA_PEER_NAME=localhost")
            managed=managed.replace("/etc/powercomm/scada-ca.crt",str(cert)).replace("/etc/powercomm/scada-client.crt",str(cert)).replace("/etc/powercomm/scada-client.key",str(key))
            unit_path.write_text(managed);command("systemctl","daemon-reload");command("systemctl","reset-failed",unit)
            controller.start()
            assert property_value("ActiveState")=="active"
            initial_heartbeat=int(property_value("WatchdogTimestampMonotonic"))
            until(lambda:int(property_value("WatchdogTimestampMonotonic")),lambda value:value>initial_heartbeat,15)
            assert "Managed runtime restored at revision systemd-revision" in command("journalctl","-u",unit,"--no-pager","-n","40")
            deploy_cli = first / "share/powercomm/packaging/deploy.py"
            def managed_deploy(action, package=None):
                options = [sys.executable, str(deploy_cli), action, "--manage-service",
                    "--prefix", str(prefix), "--data-dir", str(data), "--service", unit,
                    "--readiness", "systemd"]
                if package is not None: options += ["--package", str(package)]
                return subprocess.run(options, text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=60)
            upgrade = managed_deploy("upgrade", second)
            assert upgrade.returncode == 0, upgrade.stdout
            rollback = managed_deploy("rollback")
            assert rollback.returncode == 0, rollback.stdout
            failed = managed_deploy("upgrade", bad)
            assert failed.returncode != 0, failed.stdout
            controller.wait_ready()
            assert current_release(prefix).name == "acceptance-a"
            result["checks"].append("managed CLI upgrade, rollback and failed ExecStart recovery using systemd READY without HTTP")
            controller.stop();assert property_value("ExecMainStatus")=="0"
            result["checks"].append("managed systemd unit loads protected TLS credentials, restores IEC104 offline and services writer Watchdog")
            result["passed"]=True
    finally:
        if source is not None:
            source.terminate()
            try:source.wait(timeout=5)
            except subprocess.TimeoutExpired:source.kill();source.wait()
        result["journal"]=command("journalctl","-u",unit,"--no-pager","-n","100")
        subprocess.run(["systemctl","disable","--now",unit],stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL)
        unit_path.unlink(missing_ok=True)
        subprocess.run(["systemctl","daemon-reload"],check=True)
        subprocess.run(["systemctl","reset-failed",unit],stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL)
        shutil.rmtree(prefix,ignore_errors=True)
        if data.is_symlink(): data.unlink()
        else: shutil.rmtree(data,ignore_errors=True)
        shutil.rmtree(Path("/var/lib/private")/name,ignore_errors=True)
        if user_created:
            subprocess.run(["userdel",name],check=True)
        args.output.write_text(json.dumps(result,ensure_ascii=False,indent=2)+"\n")
    print(json.dumps({k:v for k,v in result.items() if k!="journal"},ensure_ascii=False,indent=2))

if __name__ == "__main__":
    main()
