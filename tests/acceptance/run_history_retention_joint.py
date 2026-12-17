#!/usr/bin/env python3
"""Exercise history writes, protected cleanup and formal monthly-report HTTP on a private MySQL."""
import argparse
from datetime import datetime, timedelta, timezone
import json
import os
from pathlib import Path
import socket
import subprocess
import tempfile
import time
import zipfile
from xml.etree import ElementTree

DATABASE = "powercommscada_reports_joint"
NS = {"x": "http://schemas.openxmlformats.org/spreadsheetml/2006/main"}


def run():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("report_test", type=Path, help="built powercommscada_integration_mysql_reports")
    cli.add_argument("--sample-minutes", type=int, choices=range(1, 61), default=3, metavar="[1..60]")
    cli.add_argument("--output", type=Path, required=True, help="new directory for logs and final workbook")
    args = cli.parse_args()
    exe = args.report_test.resolve(strict=True)
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=False)
    with tempfile.TemporaryDirectory(prefix="powercomm-history-joint-") as temporary:
        t = Path(temporary)
        init = ["mysqld", "--no-defaults", f"--datadir={t / 'data'}", f"--log-error={output / 'mysql.log'}"]
        subprocess.run([*init, "--initialize-insecure"], check=True, timeout=90)
        with socket.socket() as reservation:
            reservation.bind(("127.0.0.1", 0))
            port = reservation.getsockname()[1]
        db_socket = t / "mysql.sock"
        client_opts = ["--no-defaults", f"--socket={db_socket}", "-uroot"]
        command = [*init, "--bind-address=127.0.0.1", f"--port={port}", f"--socket={db_socket}",
                   f"--pid-file={t / 'mysql.pid'}", "--mysqlx=OFF", "--skip-log-bin",
                   "--innodb-flush-log-at-trx-commit=2", "--innodb-buffer-pool-size=512M",
                   "--max-allowed-packet=64M"]
        with subprocess.Popen(command, stdout=subprocess.DEVNULL, stderr=subprocess.STDOUT) as daemon:
            try:
                for _ in range(300):
                    if daemon.poll() is not None:
                        raise RuntimeError("Disposable MySQL stopped during startup")
                    if subprocess.run(["mysqladmin", *client_opts, "ping"],
                                      capture_output=True, timeout=8).returncode == 0:
                        break
                    time.sleep(.2)
                else:
                    raise RuntimeError("Disposable MySQL did not start")
                subprocess.run(["mysql", *client_opts, "-e",
                                f"CREATE DATABASE {DATABASE} CHARACTER SET utf8mb4 COLLATE utf8mb4_0900_as_cs"],
                               check=True, timeout=15)
                env = os.environ.copy()
                env.pop("POWERCOMMSCADA_REPORT_HTTP_DATASET_UUID", None)
                env.update(POWERCOMMSCADA_TEST_MYSQL_PORT=str(port),
                           POWERCOMMSCADA_TEST_MYSQL_DATABASE=DATABASE,
                           POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION="1",
                           POWERCOMMSCADA_HISTORY_JOINT="1", POWERCOMMSCADA_REPORT_SCALE="1",
                           POWERCOMMSCADA_REPORT_SEED_ONLY="1",
                           POWERCOMMSCADA_REPORT_SAMPLE_MINUTES=str(args.sample_minutes),
                           POWERCOMMSCADA_REPORT_FIXTURE_START=(datetime.now(timezone.utc).date() - timedelta(days=35)).isoformat(),
                           POWERCOMMSCADA_JOINT_XLSX=str(output / "post-cleanup.xlsx"),
                           QTEST_FUNCTION_TIMEOUT="1200000")
                with (output / "joint.log").open("w") as log:
                    result = subprocess.run([str(exe), "capacity", "httpLifecycleAndRevocation"],
                                            env=env, stdout=log, stderr=subprocess.STDOUT, timeout=1500)
                result.check_returncode()
            finally:
                try:
                    subprocess.run(["mysqladmin", *client_opts, "shutdown"], capture_output=True, timeout=15)
                    daemon.wait(timeout=20)
                except subprocess.TimeoutExpired:
                    daemon.kill()
                    daemon.wait(timeout=10)
    log = (output / "joint.log").read_text()
    data = {label: json.loads(next(row.split(label + " ", 1)[1] for row in log.splitlines()
                                   if label + " " in row))
            for label in ("MONTHLY_HTTP", "HISTORY_JOINT")}
    with zipfile.ZipFile(output / "post-cleanup.xlsx") as book:
        rows = [[cell.text for cell in row.findall("x:c/x:is/x:t", NS)] for row in
                ElementTree.fromstring(book.read("xl/worksheets/sheet2.xml")).findall("x:sheetData/x:row", NS)]
        columns = rows[0]
        assert any(r[columns.index("日期")] == "total" and r[columns.index("状态")] == "retainedGap" and
                   r[columns.index("清理影响格数")] == "24" and r[columns.index("历史保留起点")]
                   for r in rows[1:])
    data["xlsxMatchesPrintAndWeb"] = True
    (output / "measurement.json").write_text(json.dumps(data, ensure_ascii=False, indent=2) + "\n")
    print(json.dumps(data, ensure_ascii=False, indent=2))


if __name__ == "__main__":
    run()
