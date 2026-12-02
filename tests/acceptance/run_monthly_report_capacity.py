#!/usr/bin/env python3
"""Compare Release monthly-report binaries against one disposable MySQL 8 fixture."""
import argparse
import datetime
import json
import os
from pathlib import Path
import platform
import socket
import subprocess
import tempfile
import time

from run_capacity_mysql import _cleanup_instance, digest

DATABASE = "powercommscada_reports_monthly"
TABLES = ("history_samples", "calculated_history_samples", "report_chunks")


def query(client, sql):
    return subprocess.check_output([*client, "-e", sql], text=True, timeout=120).strip()

def buffer_status(client):
    rows = query(client, "SHOW GLOBAL STATUS WHERE Variable_name IN ('Innodb_buffer_pool_reads','Innodb_buffer_pool_read_requests')").splitlines()
    return {row.split("\t")[0]:int(row.split("\t")[1]) for row in rows}


def counters(client):
    text = query(client, f"SELECT OBJECT_NAME,COUNT_FETCH,SUM_TIMER_FETCH,COUNT_INSERT FROM performance_schema.table_io_waits_summary_by_table WHERE OBJECT_SCHEMA='{DATABASE}' AND OBJECT_NAME IN ('history_samples','calculated_history_samples','report_chunks')")
    tables = {row[0]: list(map(int, row[1:])) for row in (line.split("\t") for line in text.splitlines())}
    text = query(client, f"SELECT DIGEST,COUNT_STAR,SUM_ROWS_EXAMINED,SUM_ROWS_SENT,SUM_TIMER_WAIT,LEFT(DIGEST_TEXT,550) FROM performance_schema.events_statements_summary_by_digest WHERE SCHEMA_NAME='{DATABASE}' AND DIGEST IS NOT NULL AND (DIGEST_TEXT LIKE '%history_samples%' OR DIGEST_TEXT LIKE '%report_chunks%')")
    statements = {}
    for line in text.splitlines():
        key, count, examined, sent, timer, sql = line.split("\t", 5)
        statements[key] = ([int(count), int(examined), int(sent), int(timer)], sql)
    return tables, statements


def warm_dataset(client):
    start = time.monotonic()
    warm = query(client, f"""SELECT COUNT(*),SUM(OCTET_LENGTH(sample_bytes)) FROM {DATABASE}.history_samples
        FORCE INDEX (ix_history_samples_point_time) WHERE project_id='report-p' AND point_id BETWEEN 'scale-000000' AND 'scale-000099'""")
    count, size = map(int, warm.split("\t"))
    if count != 4464000: raise RuntimeError("Incomplete monthly data")
    return {"rows":count,"payloadBytes":size,"wallSecondsExcludedFromMeasurement":time.monotonic()-start,
            "order":"forced point-time index, fetch every source payload length"}


def measure_http(binary, label, env, client, out):
    warm = warm_dataset(client)
    env = env | {"POWERCOMMSCADA_REPORT_HTTP_DATASET_UUID":env["POWERCOMMSCADA_REPORT_BENCH_UUID"],"QTEST_FUNCTION_TIMEOUT":"240000"}
    log = out / ("http-"+label+".log")
    started = time.monotonic()
    with log.open("w") as stream:
        result = subprocess.run([str(binary), "httpLifecycleAndRevocation"], env=env, stdout=stream, stderr=subprocess.STDOUT, timeout=230)
    elapsed = time.monotonic()-started
    payloads = [json.loads(line.split("MONTHLY_HTTP ",1)[1]) for line in log.read_text().splitlines() if "MONTHLY_HTTP " in line]
    measurement = payloads[0] if len(payloads)==1 else None
    record = {"measurement":measurement,"exit":result.returncode,"executableSha256":digest(binary),"warm":warm,"wallSeconds":elapsed}
    (out/("http-"+label+".json")).write_text(json.dumps(record,indent=2)+"\n")
    if result.returncode!=0 and label=="baseline" and measurement and measurement.get("errorCode")=="REPORT_TIME_BUDGET": return
    if result.returncode!=0 or not measurement or measurement.get("state")!="completed":
        raise RuntimeError(f"{label} HTTP result did not complete")


def measure(binary, label, limit, points, env, client, out):
    if points == 100:
        (out / (label+".warm.json")).write_text(json.dumps(warm_dataset(client),indent=2)+"\n")
    before_buffer = buffer_status(client)
    before_tables, before_statements = counters(client)
    log = out / (label + ".stderr")
    with log.open("w") as stderr:
        started = time.monotonic()
        with (out / (label + ".json")).open("w") as stdout:
            peak = out / (label + ".rss-kib")
            subprocess.run(["/usr/bin/time", "-f", "%M", "-o", str(peak), str(binary), label, str(limit), str(points)], stdout=stdout, stderr=stderr,
                           env=env, timeout=max(120, limit / 1000 + 120), check=True)
        elapsed = time.monotonic() - started
    raw = json.loads((out / (label + ".json")).read_text())
    after_buffer = buffer_status(client)
    after_tables, after_statements = counters(client)
    table_delta = {}
    for table in TABLES:
        a, b = before_tables.get(table, [0]*3), after_tables.get(table, [0]*3)
        table_delta[table] = dict(zip(("fetch", "fetchPicoseconds", "insert"), [y-x for x,y in zip(a,b)]))
    statements = []
    for key, (b, sql) in after_statements.items():
        a = before_statements.get(key, ([0]*4, sql))[0]
        if b[0] > a[0]:
            statements.append(dict(zip(("count", "rowsExamined", "rowsSent", "picoseconds"), [y-x for x,y in zip(a,b)])) | {"digest":key,"sql":sql})
    raw.update(binarySha256=digest(binary), processWallSeconds=elapsed, processPeakRssKiB=int(peak.read_text().strip()), tableIODelta=table_delta, statementDigestDelta=statements,
               isolatedServerBufferCounters={key:after_buffer[key]-before_buffer[key] for key in before_buffer})
    (out / (label + ".json")).write_text(json.dumps(raw, indent=2) + "\n")
    return raw


def explain(client, out):
    start = int(datetime.datetime(2026, 9, 30, 16, tzinfo=datetime.timezone.utc).timestamp())
    cutoff = start + 31*86400
    cursor_minute = 44000
    cursor_seconds = start + cursor_minute*60
    sequence = 99*44640 + cursor_minute + 1
    sql = f"""EXPLAIN ANALYZE SELECT received_seconds,received_nanos,node_id,instance_id,stream_id,session_epoch,sequence,sample_bytes FROM {DATABASE}.history_samples
    WHERE project_id='report-p' AND point_id='scale-000099' AND received_seconds>={start-300} AND received_seconds<{cutoff}
    AND received_seconds>={cursor_seconds} AND (received_seconds,received_nanos,node_id,instance_id,stream_id,session_epoch,sequence)>({cursor_seconds},0,'scale-node','scale-instance','scale-stream',1,{sequence})
    ORDER BY received_seconds,received_nanos,node_id,instance_id,stream_id,session_epoch,sequence LIMIT 500"""
    (out/"tail-page-explain.txt").write_text(sql+"\n"+query(client,sql).replace("\\n","\n")+"\n")


def main(args):
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=False)
    version = subprocess.check_output(["mysqld","--no-defaults","--version"],text=True).strip()
    if "Ver 8." not in version or "MariaDB" in version:
        raise RuntimeError("Real MySQL 8 required")
    root = Path(tempfile.mkdtemp(prefix="powercomm-report-monthly-"))
    server, client = None, None
    report = {"mysql": version, "os": platform.platform(), "cpuCount": os.cpu_count(), "productionHttpAcceptance": False}
    try:
        data = root/"data"; data.mkdir()
        with (root/"init.log").open("w") as log:
            subprocess.run(["mysqld","--no-defaults","--initialize-insecure",f"--datadir={data}"],stdout=log,stderr=log,check=True,timeout=180)
        with socket.socket() as s:
            s.bind(("127.0.0.1",0)); port=s.getsockname()[1]
        client = ["mysql","--no-defaults",f"--socket={root}/mysql.sock","-uroot","--batch","--skip-column-names"]
        server = subprocess.Popen(["mysqld","--no-defaults",f"--datadir={data}","--bind-address=127.0.0.1",f"--port={port}","--mysqlx=0",
                                   f"--socket={root}/mysql.sock",f"--pid-file={root}/mysql.pid",f"--log-error={root}/mysql.log",
                                   "--innodb-buffer-pool-size=2G","--innodb-flush-log-at-trx-commit=1","--skip-log-bin"],stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL)
        for _ in range(200):
            if server.poll() is not None:
                raise RuntimeError("Disposable MySQL exited")
            if subprocess.run([*client,"-e","SELECT 1"],stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL).returncode==0:
                break
            time.sleep(.2)
        else: raise RuntimeError("Disposable MySQL startup timed out")
        query(client,f"CREATE DATABASE {DATABASE} CHARACTER SET utf8mb4 COLLATE utf8mb4_0900_as_cs")
        uuid = query(client,"SELECT @@server_uuid")
        report["mysqlSettings"] = query(client,"SELECT @@version,@@innodb_buffer_pool_size,@@innodb_flush_log_at_trx_commit,@@log_bin")
        env = os.environ.copy()
        env.pop("POWERCOMMSCADA_TEST_MYSQL_PASSWORD",None)
        env.pop("POWERCOMMSCADA_REPORT_HTTP_DATASET_UUID",None)
        env.update(POWERCOMMSCADA_TEST_MYSQL_DATABASE=DATABASE,POWERCOMMSCADA_TEST_MYSQL_PORT=str(port),POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION="1",
                   POWERCOMMSCADA_REPORT_BENCH_UUID=uuid,POWERCOMMSCADA_REPORT_SCALE="1",POWERCOMMSCADA_REPORT_SEED_ONLY="1",QTEST_FUNCTION_TIMEOUT="3600000")
        with (out/"seed.log").open("w") as log:
            subprocess.run([str(args.seed.resolve()),"capacity"],env=env,stdout=log,stderr=log,check=True,timeout=3600)
        report["seedRows"] = int(query(client,f"SELECT COUNT(*) FROM {DATABASE}.history_samples"))
        if report["seedRows"]!=4464000: raise RuntimeError("Incomplete seed")
        explain(client,out)
        results=[]
        for label,binary in [("baseline",args.baseline.resolve()),("candidate",args.candidate.resolve())]:
            result = measure(binary,label,120000,100,env,client,out)
            if result["terminal"]!="completed":
                result = measure(binary,label+"-diagnostic",900000,100,env,client,out)
            if result["terminal"]!="completed": raise RuntimeError("Incomplete diagnostic")
            results.append(result)
        for key in ["scannedRows","scannedBytes","emittedRowsIncludingIntermediate","resultRowsSha256","workbookSha256"]:
            if results[0][key]!=results[1][key]: raise RuntimeError(f"Different output: {key}")
        report["outputsMatch"]=True
        if args.http_baseline:
            for label,binary in [("baseline",args.http_baseline),("candidate",args.http_candidate)]:
                measure_http(binary.resolve(),label,env,client,out)
    finally:
        _cleanup_instance(server,client,root,report)
        (out/"run.json").write_text(json.dumps(report,indent=2)+"\n")


if __name__=="__main__":
    parser=argparse.ArgumentParser(description=__doc__)
    for name in ["seed","baseline","candidate","output"]:
        parser.add_argument("--"+name,type=Path,required=True)
    parser.add_argument("--http-baseline",type=Path)
    parser.add_argument("--http-candidate",type=Path)
    args=parser.parse_args()
    if bool(args.http_baseline)!=bool(args.http_candidate):parser.error("Supply both HTTP integration test executables")
    main(args)
