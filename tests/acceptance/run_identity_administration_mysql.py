#!/usr/bin/env python3
"""Run identity_administration persistence checks in a disposable, real MySQL 8 instance."""
import argparse
import hashlib
import http.cookiejar
import json
import os
from pathlib import Path
import shutil
import socket
import subprocess
import sys
import tempfile
import time
from urllib.error import HTTPError, URLError
from urllib.request import Request, ProxyHandler, build_opener


def verify_audit_runtime(root, build_dir, client, database, mysql_port, env):
    """Actual HTTP composition, disk backlog, SIGKILL recovery, and same-ID delivery."""
    with socket.socket() as reservation:
        reservation.bind(("127.0.0.1", 0))
        http_port = reservation.getsockname()[1]
    audit_directory = root / "audit-journal"
    audit_directory.mkdir(mode=0o700)
    configuration = {"schemaVersion": 1, "http": {"listenAddress": "127.0.0.1", "port": http_port},
        "auditJournal": {"directory": str(audit_directory), "instanceId": "acceptance-instance"},
        "identity": {"enabled": True, "allowedOrigins": [f"http://127.0.0.1:{http_port}"],
            "mysql": {"host": "127.0.0.1", "port": mysql_port, "databaseName": database,
                      "username": "root", "allowEmptyPassword": True},
            "passwordPepperSecretRefs": {"identity.password.pepper.v1": "env:POWERCOMMSCADA_IDENTITY_REVIEW_PEPPER"}}}
    config_file = root / "audit-runtime-server.json"
    config_file.write_text(json.dumps(configuration), encoding="utf-8")
    service_env = dict(env, POWERCOMMSCADA_IDENTITY_REVIEW_PEPPER="p"*32, POWERCOMMSCADA_INSECURE_LAN_HTTP="1")
    binary = Path(build_dir).resolve() / "server/app/powercommscada-server"
    origin = f"http://127.0.0.1:{http_port}"
    opener = build_opener(ProxyHandler({}))
    service = None
    trigger = False
    def sql(statement):
        return subprocess.check_output(client + ["-N", "-B", database, "-e", statement], text=True, timeout=10).strip()
    def wait_health(predicate):
        deadline = time.monotonic()+20
        while time.monotonic()<deadline:
            if service.poll() is not None:
                raise RuntimeError("Disposable audit service exited")
            try:
                report = json.load(opener.open(origin+"/api/v1/health", timeout=3))
                check = next(c for c in report["checks"] if c["name"]=="runtime-audit")
                fields = dict(part.split("=", 1) for part in check["detail"].split("; "))
                if predicate(check, fields): return fields
            except (OSError, ValueError, KeyError, StopIteration): pass
            time.sleep(0.05)
        raise RuntimeError("Audit runtime health condition timed out")
    with (root/"audit-runtime-service.log").open("w") as log:
        def start():
            return subprocess.Popen([str(binary), "-c", str(config_file)], env=service_env, stdout=log, stderr=subprocess.STDOUT)
        try:
            service = start()
            wait_health(lambda check,f: check["status"]=="ok" and f["mode"]=="durable" and int(f["committed"])>=1)
            # Verify the real 60-second timer, rather than only stop-time rotation.
            with opener.open(origin+"/api/v1/web/host",timeout=5) as response:
                if response.status!=200:raise RuntimeError("Host request failed")
                response.read()
            deadline=time.monotonic()+75
            while time.monotonic()<deadline:
                if service.poll() is not None:raise RuntimeError("Audit service exited before periodic sample")
                if sql("SELECT COUNT(*) FROM iam_administration_audit WHERE action='performance.http.window'")!="0":break
                time.sleep(0.5)
            else:raise RuntimeError("Periodic HTTP performance window was not persisted")
            print(json.dumps({"periodicHttpPerformanceWindow":"passed","intervalSeconds":60}),flush=True)
            sql("CREATE TRIGGER runtime_audit_refuse BEFORE INSERT ON iam_administration_audit FOR EACH ROW SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT='acceptance unavailable'")
            trigger = True
            request = Request(origin+"/api/v1/auth/login", data=b'{"schemaVersion":1}', headers={"Content-Type":"application/json"}, method="POST")
            try:
                opener.open(request, timeout=5)
                raise RuntimeError("Missing Origin unexpectedly accepted")
            except HTTPError as error:
                if error.code != 403: raise
                error.read()
            wait_health(lambda check,f: check["status"]=="degraded" and f["deliveryBlocked"]=="1" and int(f["durablePending"])>=1)
            pending = [json.loads(p.read_bytes()) for p in (audit_directory/"runtime").glob("[0-9]*.json")]
            record = next(p for p in pending if p["record"]["action"]=="identity.login.rejected")
            stable_id = record["record"]["stableId"]
            if not all(c in "0123456789abcdef-" for c in stable_id): raise RuntimeError("Unexpected generated audit ID")
            service.kill()
            service.wait(timeout=10)
            sql("DROP TRIGGER runtime_audit_refuse")
            trigger = False
            service = start()
            fields = wait_health(lambda check,f: check["status"]=="ok" and int(f["durablePending"])==0 and int(f["committed"])>=2)
            actual = sql("SELECT audit_id,payload_sha256 FROM iam_administration_audit WHERE audit_id='"+stable_id+"'")
            if actual != stable_id+"\t"+record["payloadSha256"]:
                raise RuntimeError("HTTP audit recovery identity/digest mismatch")
            # Complete a fresh API request in the new generation; health probes are excluded.
            try:
                opener.open(Request(origin+"/api/v1/auth/login",data=b'{"schemaVersion":1}',headers={"Content-Type":"application/json"},method="POST"),timeout=5)
            except HTTPError as error:
                if error.code!=403: raise
                error.read()
            service.terminate()
            service.wait(timeout=30)
            window=sql("SELECT JSON_UNQUOTE(JSON_EXTRACT(detail_json,'$.requestCount')),JSON_UNQUOTE(JSON_EXTRACT(detail_json,'$.deniedCount')) FROM iam_administration_audit WHERE action='performance.http.window' ORDER BY audit_sequence DESC LIMIT 1")
            if window!="1\t1":raise RuntimeError("Final HTTP performance window was not persisted after request drain")
            print(json.dumps({"auditRuntime":"passed", "mode":fields["mode"], "sameIdAfterSigkill":True,
                              "durablePending":int(fields["durablePending"]),"httpPerformanceWindow":"passed"}), flush=True)
        finally:
            if service is not None and service.poll() is None:
                service.terminate()
                try:
                    service.wait(timeout=30)
                except subprocess.TimeoutExpired:
                    service.kill()
                    service.wait(timeout=10)
            if trigger:
                sql("DROP TRIGGER runtime_audit_refuse")


def verify_audit_retention(root, build_dir, client, port, env):
    database="powercommscada_audit_retention_cli"
    subprocess.run(client+["-e",f"CREATE DATABASE {database} CHARACTER SET utf8mb4 COLLATE utf8mb4_0900_as_cs"],check=True,timeout=10)
    test_env=env.copy();test_env["POWERCOMMSCADA_TEST_MYSQL_DATABASE"]=database
    shared=Path(build_dir).resolve()/"tests/integration/powercommscada_integration_mysql_shared_audit"
    subprocess.run([str(shared),"retentionIsAtomicIdempotentAndKeepsReplayEvidence"],env=test_env,check=True,timeout=120)
    binary=Path(build_dir).resolve()/"server/tools/audit-retention/powercommscada-audit-retention"
    private=root/"retention-private";private.mkdir(mode=0o700)
    policy=private/"policy.json"
    values={"schemaVersion":1,"cleanupEnabled":False,"categoryDays":{"operation":0,"event":180,"security":0,"performance":7,"network":30,"system":30},"batchLimit":200,"minimumArchiveFreeBytes":0}
    policy.write_text(json.dumps(values));policy.chmod(0o600)
    cli_env=env.copy();cli_env["POWERCOMMSCADA_AUDIT_MAINTENANCE_PASSWORD"]=""
    connection=["--port",str(port),"--database",database,"--username","root"]
    def call(operation,extra,ok=True):
        result=subprocess.run([str(binary),operation]+connection+extra,env=cli_env,text=True,capture_output=True,timeout=40)
        if (result.returncode==0)!=ok:raise RuntimeError("Retention CLI expectation failed: "+result.stderr)
        return json.loads(result.stdout) if ok else None
    preview=private/"preview.json"
    report=call("cycle",["--policy",str(policy),"--output",str(preview)])
    if report["recordCount"]!=2 or "retiredCount" in report:raise RuntimeError("Retention disabled cycle changed records or missed eligible sources")
    call("prune",["--policy",str(policy),"--input",str(preview),"--expected-sha256",report["archiveSha256"]],False)
    values["cleanupEnabled"]=True;policy.write_text(json.dumps(values))
    archive=private/"archive.json";report=call("archive",["--policy",str(policy),"--output",str(archive)])
    pin=report["archiveSha256"]
    call("verify",["--input",str(archive),"--expected-sha256",pin])
    call("prune",["--policy",str(policy),"--input",str(archive),"--expected-sha256","0"*64],False)
    values["cleanupEnabled"]=False;policy.write_text(json.dumps(values))
    call("prune",["--policy",str(policy),"--input",str(archive),"--expected-sha256",pin],False)
    values["cleanupEnabled"]=True;policy.write_text(json.dumps(values))
    report=call("prune",["--policy",str(policy),"--input",str(archive),"--expected-sha256",pin])
    if report["retiredCount"]!=2:raise RuntimeError("Retention CLI did not retire exact archived sources")
    repeated=call("prune",["--policy",str(policy),"--input",str(archive),"--expected-sha256",pin])
    if repeated["retiredCount"]!=0:raise RuntimeError("Retention CLI retry was not idempotent")
    # Offline lookup must still return the original payload after live rows were retired.
    offline_env=env.copy();offline_env.pop("POWERCOMMSCADA_AUDIT_MAINTENANCE_PASSWORD",None)
    def query(extra):
        result=subprocess.run([str(binary),"query","--input",str(archive),"--expected-sha256",pin,
            "--scope","project","--project-id","retention-project","--limit","1"]+extra,
            env=offline_env,capture_output=True,text=True,check=True,timeout=10)
        return json.loads(result.stdout)
    first=query(["--category","network"])
    second=query(["--category","network","--cursor",first["nextCursor"]])
    originals=[first["records"][0],second["records"][0]]
    if not first["hasMore"] or second["hasMore"] or {r["event"]["stableId"] for r in originals}!={"retention-original-c","retention-late-commit"}:
        raise RuntimeError("Retired archive lookup lost original identities or pagination")
    for row in originals:
        payload=json.dumps(row["event"],ensure_ascii=False,sort_keys=True,separators=(',',':')).encode()
        if hashlib.sha256(payload).hexdigest()!=row["payloadSha256"]:raise RuntimeError("Retired original payload digest mismatch")
    print(json.dumps({"retiredArchiveQuery":"passed","originalRecords":2,"databaseCredentials":False}),flush=True)
    # Different retention sweeps overlap. Preserve original rows once, with both
    # pinned archive hashes, after the database payload has already been removed.
    archive_set={"schemaVersion":1,"recordType":"auditRetentionSet","targetSha256":report["targetSha256"],
        "archives":[{"archiveFile":path.name,"archiveSha256":hashlib.sha256(path.read_bytes()).hexdigest()}
                    for path in (archive,preview)]}
    set_bytes=json.dumps(archive_set,ensure_ascii=False,sort_keys=True,separators=(',',':')).encode()
    set_file=private/"set.json";set_file.write_bytes(set_bytes);set_file.chmod(0o600)
    def query_set(extra):
        result=subprocess.run([str(binary),"query-set","--input",str(set_file),"--expected-sha256",hashlib.sha256(set_bytes).hexdigest(),
            "--scope","project","--project-id","retention-project","--category","network","--limit","1"]+extra,
            env=offline_env,capture_output=True,text=True,check=True,timeout=10)
        return json.loads(result.stdout)
    set_first=query_set([]);set_second=query_set(["--cursor",set_first["nextCursor"]])
    merged=[set_first["records"][0],set_second["records"][0]]
    if not set_first["hasMore"] or set_second["hasMore"] or set_first["coverage"]!="listedArchivesOnly":
        raise RuntimeError("Retired archive set pagination or coverage mismatch")
    for expected,row in zip(originals,merged):
        if {k:v for k,v in row.items() if k!="archiveSha256s"}!=expected or len(row["archiveSha256s"])!=2:
            raise RuntimeError("Retired archive set did not preserve/deduplicate original evidence")
    print(json.dumps({"retiredArchiveSetQuery":"passed","originalRecords":2,"overlapProvenance":2,"databaseCredentials":False}),flush=True)
    cycled=call("cycle",["--policy",str(policy),"--output",str(private/"empty-cycle.json")])
    if cycled["retiredCount"]!=0 or cycled["recordCount"]!=0:raise RuntimeError("Retention cycle did not protect permanent receipts")
    # Existing evidence cannot be overwritten, and links / public files are refused.
    call("archive",["--policy",str(policy),"--output",str(archive)],False)
    archive.chmod(0o644);call("verify",["--input",str(archive),"--expected-sha256",pin],False);archive.chmod(0o600)
    link=private/"link.json";link.symlink_to(archive);call("verify",["--input",str(link),"--expected-sha256",pin],False)
    hard=private/"hard.json";os.link(archive,hard);call("verify",["--input",str(archive),"--expected-sha256",pin],False);hard.unlink()
    values["minimumArchiveFreeBytes"]=1099511627776;policy.write_text(json.dumps(values))
    if __import__('shutil').disk_usage(private).free<values["minimumArchiveFreeBytes"]:
        call("archive",["--policy",str(policy),"--output",str(private/"no-space.json")],False)
    print(json.dumps({"auditRetention":"passed","exactRetired":2,"repeatRetired":0,"privateFiles":"passed","appendOnlyDenied":"passed","backupReceipts":"passed"}),flush=True)


def verify_audit_maintenance(root, build_dir, client, port, env):
    database = "powercommscada_audit_maintenance_cli"
    def sql(statement):
        return subprocess.check_output(client + ["-N", "-e", statement], text=True, timeout=10).strip()
    sql(f"CREATE DATABASE {database} CHARACTER SET utf8mb4 COLLATE utf8mb4_0900_as_cs")
    test_env = env.copy();test_env["POWERCOMMSCADA_TEST_MYSQL_DATABASE"] = database
    shared = Path(build_dir).resolve() / "tests/integration/powercommscada_integration_mysql_shared_audit"
    subprocess.run([str(shared), "retentionIsAtomicIdempotentAndKeepsReplayEvidence"], env=test_env, check=True, timeout=120)
    sql("CREATE USER 'maintenance_append'@'127.0.0.1' IDENTIFIED BY ''")
    sql(f"GRANT SELECT,INSERT ON `{database}`.iam_administration_audit TO 'maintenance_append'@'127.0.0.1'")
    private = root / "maintenance-private";private.mkdir(mode=0o700)
    work = private / "work";work.mkdir(mode=0o700)
    executable = private / "powercommscada-audit-retention"
    shutil.copy2(Path(build_dir).resolve() / "server/tools/audit-retention/powercommscada-audit-retention", executable)
    executable.chmod(0o700)
    source = Path(__file__).resolve().parents[2]
    policy_values = json.loads((source / "config/audit-retention.example.json").read_text())
    policy_values.update(batchLimit=1, minimumArchiveFreeBytes=0)
    policy = private / "policy.json";policy.write_text(json.dumps(policy_values));policy.chmod(0o600)
    values = json.loads((source / "config/audit-maintenance.example.json").read_text())
    values.update(enabled=True, port=port, database=database, username="maintenance_append",
        retentionExecutable=str(executable),
        policyFile=str(policy), workDirectory=str(work), maximumBatches=1, maximumDurationSeconds=60,
        minimumFreeBytes=0)
    config = private / "config.json";config.write_text(json.dumps(values));config.chmod(0o600)
    tool = source / "tools/ops/audit_maintenance.py"
    cli_env = env.copy();cli_env[values["passwordEnvironment"]] = ""
    def call(ok=True):
        result = subprocess.run([sys.executable, str(tool), "--config", str(config)], env=cli_env,
                                capture_output=True, text=True, timeout=90)
        if (result.returncode == 0) != ok:
            raise RuntimeError("Maintenance CLI unexpected result: " + result.stdout)
        return json.loads(result.stdout)
    first = call()
    if first["status"] != "budget" or first["batches"] != 1 or first["afterSequence"] == "0":
        raise RuntimeError("Maintenance did not preserve bounded cursor")
    before = first["afterSequence"]
    if call()["afterSequence"] == before:
        raise RuntimeError("Maintenance did not resume cursor")
    # Enabling the separate policy restarts a sweep; append-only credentials cannot clean rows.
    policy_values["cleanupEnabled"] = True;policy.write_text(json.dumps(policy_values))
    values["maximumBatches"] = 100;config.write_text(json.dumps(values))
    refused = call(False)
    if refused["reasonCode"] != "NATIVE_PRUNE_FAILED" or not refused["pendingArchive"]:
        raise RuntimeError("Maintenance did not preserve denied cleanup evidence")
    pending_before = json.loads((work / "state.json").read_text())["pending"]
    sql(f"GRANT DELETE ON `{database}`.iam_administration_audit TO 'maintenance_append'@'127.0.0.1'")
    # Kill exactly after actual native prune commits and before its checkpoint advances.
    fault = private / "crash_after_prune.py"
    fault.write_text("import json, os, pathlib, sys\n"
        "sys.path.insert(0, sys.argv[1])\nimport audit_maintenance as m\n"
        "original=m.write_at\n"
        "def stop_after_commit(directory,name,value,replace=False):\n"
        "    if name=='state.json' and value['pending'] is None and m.audit_spool.parse(m.read_at(directory,name))['pending'] is not None:\n"
        "        os._exit(77)\n"
        "    original(directory,name,value,replace)\n"
        "m.write_at=stop_after_commit\nm.run(m.config_from(sys.argv[2]))\n")
    fault.chmod(0o600)
    crashed = subprocess.run([sys.executable, str(fault), str(tool.parent), str(config)], env=cli_env, timeout=40)
    if crashed.returncode != 77 or json.loads((work / "state.json").read_text())["pending"] != pending_before:
        raise RuntimeError("Maintenance crash test did not preserve original pending checkpoint")
    completed = call()
    if completed["status"] != "complete" or completed["pendingArchive"] or completed["retiredCount"] != 1:
        raise RuntimeError("Maintenance did not idempotently retry and finish")
    if sql(f"SELECT COUNT(*) FROM `{database}`.iam_administration_audit WHERE audit_id IN ('retention-original-c','retention-late-commit')") != "0":
        raise RuntimeError("Maintenance missed source rows")
    for pin in work.glob("*.pin.json"):
        row = json.loads(pin.read_text());archive = work / row["archiveFile"]
        if hashlib.sha256(archive.read_bytes()).hexdigest() != row["archiveSha256"]:
            raise RuntimeError("Maintenance evidence pin mismatch")
    # A repeated sweep leaves the permanent receipts intact.
    again = call()
    if again["retiredCount"] != 0 or not again["sweepComplete"]:
        raise RuntimeError("Maintenance repeat changed permanent receipts")
    print(json.dumps({"auditMaintenance":"passed", "boundedResume":True, "appendOnlyDenied":True,
        "crashAfterPrune":"replayed-original-archive", "remainingRetired":1, "immutablePins":True}), flush=True)


def verify_audit_network(root,build_dir,client,port,env):
    database="powercommscada_audit_network_cli"
    subprocess.run(client+["-e",f"CREATE DATABASE {database} CHARACTER SET utf8mb4 COLLATE utf8mb4_0900_as_cs"],check=True,timeout=10)
    test_env=env.copy();test_env["POWERCOMMSCADA_TEST_MYSQL_DATABASE"]=database
    binary=Path(build_dir).resolve()/"tests/integration/powercommscada_integration_mysql_shared_audit"
    subprocess.run([str(binary),"sampledNetworkJournalPersistsAndArchivesSafeFacts"],env=test_env,check=True,timeout=120)
    defaults=root/"network-archive.cnf";defaults.write_text(f"[client]\nuser=root\nsocket={root}/mysql.sock\n");defaults.chmod(0o600)
    tool=Path(__file__).resolve().parents[2]/"tools/ops/audit_archive.py"
    directory=root/"network-archive"
    result=json.loads(subprocess.check_output([sys.executable,str(tool),"export","--defaults-file",str(defaults),"--database",database,
        "--project","network-project","--output",str(directory)],text=True,timeout=40))
    checked=json.loads(subprocess.check_output([sys.executable,str(tool),"verify",str(directory),"--expected-manifest-sha256",result["manifestSha256"]],text=True,timeout=10))
    if checked["recordCount"]!=3 or checked["legacyUnverifiedCount"]!=0:raise RuntimeError("Network archive coverage mismatch")
    print(json.dumps({"networkAudit":"passed","records":3,"durableJournal":"network","uint64Delta":"30","sourceNanos":999999999,"nativeBackupAndPythonArchive":"passed"}),flush=True)


def verify_archive_http(root,build_dir,client,database,mysql_port,env):
    """Actual product routes/config/transport and access-audit, without a live deployment."""
    with socket.socket() as reservation:
        reservation.bind(("127.0.0.1",0));http_port=reservation.getsockname()[1]
    origin=f"http://127.0.0.1:{http_port}";manifest=root/"web-archives/set.json"
    config={"schemaVersion":1,"http":{"listenAddress":"127.0.0.1","port":http_port},
        "auditArchiveRead":{"manifestFile":str(manifest),"manifestSha256":hashlib.sha256(manifest.read_bytes()).hexdigest()},
        "identity":{"enabled":True,"allowedOrigins":[origin],"mysql":{"host":"127.0.0.1","port":mysql_port,"databaseName":database,"username":"root","allowEmptyPassword":True},
            "passwordPepperSecretRefs":{"identity.password.pepper.v1":"env:POWERCOMMSCADA_IDENTITY_REVIEW_PEPPER"}}}
    config_file=root/"archive-http-server.json";config_file.write_text(json.dumps(config));config_file.chmod(0o600)
    from urllib.request import HTTPCookieProcessor
    from urllib.error import HTTPError
    opener=build_opener(ProxyHandler({}),HTTPCookieProcessor(http.cookiejar.CookieJar()))
    service_env=dict(env,POWERCOMMSCADA_IDENTITY_REVIEW_PEPPER="p"*32,POWERCOMMSCADA_INSECURE_LAN_HTTP="1")
    with (root/"archive-http-server.log").open("w") as log:
        service=subprocess.Popen([str(Path(build_dir).resolve()/"server/app/powercommscada-server"),"-c",str(config_file)],env=service_env,stdout=log,stderr=subprocess.STDOUT)
        try:
            deadline=time.monotonic()+25
            while time.monotonic()<deadline:
                if service.poll() is not None:raise RuntimeError("Archive HTTP product service exited")
                try:
                    with opener.open(origin+"/api/v1/health",timeout=2) as response:
                        if response.status==200:break
                except OSError:pass
                time.sleep(.05)
            else:raise RuntimeError("Archive HTTP product startup timed out")
            login=Request(origin+"/api/v1/auth/login",data=json.dumps({"schemaVersion":"1","username":"admin","password":"Bootstrap-Identity-Password!2026"}).encode(),headers={"Origin":origin,"Content-Type":"application/json"})
            with opener.open(login,timeout=20) as response:
                if response.status!=200:raise RuntimeError("Archive HTTP login failed")
                response.read()
            with opener.open(origin+"/api/v1/iam/administration?schemaVersion=1&projectId=default-project&section=audit&action=audit.retention.record&subjectId=archive-original-project",timeout=10) as response:
                body=json.load(response)
            if body.get("auditArchiveReadEnabled") is not True or len(body["audit"])!=1:raise RuntimeError("Product archive configuration/capability missing")
            receipt=body["audit"][0];url=origin+"/api/v1/iam/audit-archive?schemaVersion=1&projectId=default-project&auditScope=project&receiptAuditId="+receipt["auditId"]
            with opener.open(url,timeout=20) as response:
                original=json.load(response)
                if "no-store" not in response.headers.get("Cache-Control",""):raise RuntimeError("Archive HTTP cache protection missing")
            event=original["original"]["event"]
            if event["stableId"]!="archive-original-project" or event["details"]["sampledNanos"]!=999999999 or event["details"]["currentDisplayName"]!="归档中文原文":raise RuntimeError("Product route changed archived original")
            if hashlib.sha256(json.dumps(event,ensure_ascii=False,sort_keys=True,separators=(',',':')).encode()).hexdigest()!=original["original"]["payloadSha256"]:raise RuntimeError("Product route original digest mismatch")
            path=root/"web-archives/a.json";before=path.read_bytes();path.write_bytes(before+b'\n')
            try:
                try:opener.open(url,timeout=20);raise RuntimeError("Corrupt archive escaped product route")
                except HTTPError as error:
                    failure=json.load(error)
                    if error.code!=503 or "original" in failure:raise RuntimeError("Corrupt route did not fail closed")
            finally:path.write_bytes(before)
            print(json.dumps({"archiveProductHttp":"passed","configuredPrivateManifest":True,"currentSession":True,"originalNanos":999999999,"cacheDisabled":True,"corruptArchiveDenied":True}),flush=True)
        finally:
            service.terminate()
            try:service.wait(timeout=30)
            except subprocess.TimeoutExpired:service.kill();service.wait(timeout=10)


def run(args):
    binary = Path(args.build_dir).resolve() / "tests/integration/powercommscada_integration_mysql_identity_administration"
    if not binary.is_file():
        raise RuntimeError("Build powercommscada_integration_mysql_identity_administration first")
    for tool in (args.mysqld, args.mysql):
        if not shutil.which(tool):
            raise RuntimeError(f"Required installed tool missing: {tool}")
    version = subprocess.check_output([args.mysqld, "--version"], text=True)
    if "Ver 8." not in version or "MariaDB" in version:
        raise RuntimeError("This regression requires real MySQL 8")
    print(version.strip(), flush=True)
    root = Path(tempfile.mkdtemp(prefix="powercommscada-identity_administration-"))
    server = None
    client = None
    try:
        data = root / "data"
        data.mkdir()
        with (root / "initialize.log").open("w") as log:
            subprocess.run([args.mysqld, "--no-defaults", "--initialize-insecure", f"--datadir={data}"],
                           check=True, stdout=log, stderr=subprocess.STDOUT, timeout=60)
        with socket.socket() as reservation:
            reservation.bind(("127.0.0.1", 0))
            port = reservation.getsockname()[1]
        client = [args.mysql, "--no-defaults", f"--socket={root}/mysql.sock", "-uroot"]
        server = subprocess.Popen([args.mysqld, "--no-defaults", f"--datadir={data}",
            "--bind-address=127.0.0.1", f"--port={port}", "--mysqlx=0", f"--socket={root}/mysql.sock",
            f"--pid-file={root}/mysql.pid", f"--log-error={root}/mysql.log"],
            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        for _ in range(150):
            if server.poll() is not None:
                raise RuntimeError("Disposable MySQL failed to start")
            if subprocess.run(client + ["-e", "SELECT 1"], stdout=subprocess.DEVNULL,
                              stderr=subprocess.DEVNULL, timeout=5).returncode == 0:
                break
            time.sleep(0.2)
        else:
            raise RuntimeError("Disposable MySQL startup timed out")
        if args.retention_only:
            retention_env=os.environ.copy();retention_env.pop("POWERCOMMSCADA_TEST_MYSQL_PASSWORD",None)
            retention_env.update(POWERCOMMSCADA_TEST_MYSQL_PORT=str(port),POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION="1")
            verify_audit_retention(root,args.build_dir,client,port,retention_env)
            return
        if args.network_only:
            network_env=os.environ.copy();network_env.pop("POWERCOMMSCADA_TEST_MYSQL_PASSWORD",None)
            network_env.update(POWERCOMMSCADA_TEST_MYSQL_PORT=str(port),POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION="1")
            verify_audit_network(root,args.build_dir,client,port,network_env)
            return
        if args.maintenance_only:
            maintenance_env = os.environ.copy();maintenance_env.pop("POWERCOMMSCADA_TEST_MYSQL_PASSWORD", None)
            maintenance_env.update(POWERCOMMSCADA_TEST_MYSQL_PORT=str(port), POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION="1")
            verify_audit_maintenance(root, args.build_dir, client, port, maintenance_env)
            return
        database = "powercommscada_identity_admin_acceptance"
        subprocess.run(client + ["-e", f"CREATE DATABASE {database} CHARACTER SET utf8mb4 COLLATE utf8mb4_0900_as_cs"],
                       check=True, timeout=10)
        env = os.environ.copy()
        env.pop("POWERCOMMSCADA_TEST_MYSQL_PASSWORD", None)
        env.update(POWERCOMMSCADA_TEST_MYSQL_DATABASE=database,
                   POWERCOMMSCADA_TEST_MYSQL_PORT=str(port), POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION="1")
        if args.case=="archivedOriginalReadAuthorizationAndRevocation":
            exported=root/"web-archives";exported.mkdir(mode=0o700);env["POWERCOMM_TEST_ARCHIVE_EXPORT"]=str(exported)
        subprocess.run([str(binary)] + ([args.case] if args.case else []), env=env, check=True, timeout=120)
        if args.case=="archivedOriginalReadAuthorizationAndRevocation":verify_archive_http(root,args.build_dir,client,database,port,env)
        extra_suites = (
            ("shared_audit", "powercommscada_audit_acceptance"),
            ("identity_maintenance", "powercommscada_identity_maintenance_acceptance"),
        )
        for suite, extra_database in (extra_suites[:1] if args.case else extra_suites):
            extra_binary = Path(args.build_dir).resolve() / f"tests/integration/powercommscada_integration_mysql_{suite}"
            if not extra_binary.is_file():
                raise RuntimeError(f"Build powercommscada_integration_mysql_{suite} first")
            subprocess.run(client + ["-e", f"CREATE DATABASE {extra_database} CHARACTER SET utf8mb4 COLLATE utf8mb4_0900_as_cs"],
                           check=True, timeout=10)
            extra_env = env.copy()
            extra_env["POWERCOMMSCADA_TEST_MYSQL_DATABASE"] = extra_database
            subprocess.run([str(extra_binary)], env=extra_env, check=True, timeout=120)
        defaults = root / "archive-client.cnf"
        defaults.write_text(f"[client]\nuser=root\nsocket={root}/mysql.sock\n", encoding="utf-8")
        defaults.chmod(0o600)
        archive_tool = Path(__file__).resolve().parents[2] / "tools/ops/audit_archive.py"
        archive = root / "audit-archive"
        capture = subprocess.check_output([sys.executable, str(archive_tool), "export",
            "--defaults-file", str(defaults), "--database", database, "--project", "default-project",
            "--output", str(archive)], text=True, timeout=40)
        manifest = json.loads(capture)
        subprocess.run([sys.executable, str(archive_tool), "verify", str(archive),
            "--expected-manifest-sha256", manifest["manifestSha256"]], check=True, timeout=10)
        if args.verify_audit_runtime:
            verify_audit_runtime(root,args.build_dir,client,database,port,env)
        if args.verify_audit_retention:
            verify_audit_retention(root,args.build_dir,client,port,env)
        if args.serve_for_review:
            with socket.socket() as reservation:
                reservation.bind(("127.0.0.1", 0))
                http_port = reservation.getsockname()[1]
            configuration = {"schemaVersion": 1, "http": {"listenAddress": "127.0.0.1", "port": http_port},
                "identity": {"enabled": True, "allowedOrigins": [f"http://127.0.0.1:{http_port}"],
                    "mysql": {"host": "127.0.0.1", "port": port, "databaseName": database,
                        "username": "root", "allowEmptyPassword": True},
                    "passwordPepperSecretRefs": {"identity.password.pepper.v1": "env:POWERCOMMSCADA_IDENTITY_REVIEW_PEPPER"}}}
            config_file = root / "server.json"
            config_file.write_text(json.dumps(configuration), encoding="utf-8")
            review_env = env.copy()
            review_env.update(POWERCOMMSCADA_IDENTITY_REVIEW_PEPPER="p" * 32, POWERCOMMSCADA_INSECURE_LAN_HTTP="1")
            service_binary = Path(args.build_dir).resolve() / "server/app/powercommscada-server"
            service_log = (root / "service.log").open("w")
            service = subprocess.Popen([str(service_binary), "-c", str(config_file)], env=review_env,
                stdout=service_log, stderr=subprocess.STDOUT)
            try:
                time.sleep(1)
                if service.poll() is not None:
                    raise RuntimeError(f"Review service exited; see {root}/service.log")
                print(f"IDENTITY_REVIEW_URL=http://127.0.0.1:{http_port} REVIEW_LOG={root}/service.log", flush=True)
                while input("Press Enter to stop, or r then Enter to restart the disposable review service: ").strip().lower() == "r":
                    service.terminate()
                    service.wait(timeout=30)
                    service = subprocess.Popen([str(service_binary), "-c", str(config_file)], env=review_env,
                        stdout=service_log, stderr=subprocess.STDOUT)
                    time.sleep(1)
                    if service.poll() is not None:
                        raise RuntimeError("Restarted review service failed")
                    print(f"IDENTITY_REVIEW_URL=http://127.0.0.1:{http_port}", flush=True)
            finally:
                if service.poll() is None:
                    service.terminate()
                    service.wait(timeout=30)
                service_log.close()
    finally:
        if server is not None and server.poll() is None:
            if client is not None:
                subprocess.run(client + ["-e", "SHUTDOWN"], stdout=subprocess.DEVNULL,
                               stderr=subprocess.DEVNULL, timeout=10)
            try:
                server.wait(timeout=20)
            except subprocess.TimeoutExpired:
                server.kill()
                server.wait(timeout=10)
        if server is None or server.poll() is not None:
            shutil.rmtree(root)
        else:
            print(f"MySQL still running; preserved {root}", flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", required=True)
    parser.add_argument("--mysqld", default="mysqld")
    parser.add_argument("--mysql", default="mysql")
    parser.add_argument("--case", choices=["unifiedInstanceAuditPermissionsAndRevocation","archivedOriginalReadAuthorizationAndRevocation","protocolEventPersistenceAssociationAndRevocation"], help="Run the unified audit scope case and existing shared-audit regressions")
    parser.add_argument("--verify-audit-runtime", action="store_true", help="Verify the actual service durable audit health and SIGKILL recovery")
    parser.add_argument("--verify-audit-retention", action="store_true", help="Verify local retention CLI, transactional cleanup, replay and private files")
    parser.add_argument("--retention-only", action="store_true", help="Run only the isolated retention repository and CLI acceptance")
    parser.add_argument("--network-only", action="store_true", help="Run only the isolated network journal, full backup and archive acceptance")
    parser.add_argument("--maintenance-only", action="store_true", help="Run isolated bounded sweep, denied cleanup and crash-after-commit retry")
    parser.add_argument("--serve-for-review", action="store_true", help="After tests, serve the disposable SCADA instance on loopback until Enter is pressed")
    try:
        run(parser.parse_args())
    except (OSError, RuntimeError, subprocess.SubprocessError) as error:
        parser.exit(1, f"Identity administration regression failed: {error}\n")
