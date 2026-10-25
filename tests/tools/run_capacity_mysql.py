#!/usr/bin/env python3
"""Measure history appendBatch only in a new disposable loopback MySQL 8 instance.

The runner accepts no existing database, endpoint or credentials. It never uses
the user's defaults file, and retains version, durable settings and raw cases in
one JSON report. Run baseline and candidate serially with identical arguments.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
from pathlib import Path
import platform
import shutil
import socket
import subprocess
import sys
import tempfile
import time


def digest(path: Path) -> str:
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def _cleanup_instance(server, client, root: Path, report: dict):
    """Only remove this runner's directory after its child is proved stopped."""
    errors = report.setdefault("cleanupErrors", [])

    def failed(stage, error):
        errors.append({"stage": stage, "type": type(error).__name__, "message": str(error)})

    def stopped():
        if server is None:
            return True
        try:
            return server.poll() is not None
        except OSError as error:
            failed("poll", error)
            return False

    if not stopped():
        try:
            shutdown = subprocess.run(client + ["-e", "SHUTDOWN"], stdout=subprocess.DEVNULL,
                                      stderr=subprocess.PIPE, text=True, timeout=10)
            report["shutdownExitCode"] = shutdown.returncode
            if shutdown.returncode != 0:
                failed("sqlShutdown", RuntimeError(f"SQL SHUTDOWN exited {shutdown.returncode}"))
                report["shutdownStderr"] = (shutdown.stderr or "")[-2000:]
            else:
                server.wait(timeout=90)
        except (OSError, subprocess.SubprocessError) as error:
            failed("sqlShutdown", error)
        if not stopped():
            try:
                server.terminate()
                server.wait(timeout=10)
            except subprocess.TimeoutExpired as error:
                failed("terminateWait", error)
                try:
                    server.kill()
                    server.wait(timeout=10)
                except (OSError, subprocess.SubprocessError) as kill_error:
                    failed("kill", kill_error)
            except (OSError, subprocess.SubprocessError) as error:
                # AppArmor can reject signalling mysqld. Do not let that replace
                # the benchmark error, or pretend this process is safe to delete.
                failed("terminate", error)

    report["instanceStopped"] = stopped()
    report["temporaryDirectoryRemoved"] = False
    if report["instanceStopped"]:
        try:
            shutil.rmtree(root)
            report["temporaryDirectoryRemoved"] = True
        except OSError as error:
            failed("removeTemporaryDirectory", error)
    report["cleanupCompleted"] = report["instanceStopped"] and report["temporaryDirectoryRemoved"]
    if not report["cleanupCompleted"]:
        report["preservedTemporaryDirectory"] = str(root)
        if server is not None:
            report["preservedServerPid"] = server.pid


def _persist_report(output: Path, report: dict) -> bool:
    try:
        output.write_text(json.dumps(report, indent=2) + "\n")
        return True
    except OSError as error:
        # A genuinely unwritable destination cannot be guaranteed. Preserve the
        # primary exception and emit the complete diagnostic report as fallback.
        report.setdefault("reportWriteErrors", []).append({"type": type(error).__name__, "message": str(error)})
        print(json.dumps(report, indent=2), file=sys.stderr, flush=True)
        return False


def _finalize_instance(server, client, root: Path, output: Path, report: dict) -> bool:
    try:
        _cleanup_instance(server, client, root, report)
    except Exception as error:
        # Unexpected cleanup failures must still leave evidence of the original
        # benchmark failure, and must never justify deleting a running instance.
        report.setdefault("cleanupErrors", []).append({"stage": "cleanup", "type": type(error).__name__, "message": str(error)})
        report["cleanupCompleted"] = False
        report["preservedTemporaryDirectory"] = str(root)
    finally:
        saved = _persist_report(output, report)
    return saved


def run(args):
    binary = Path(args.binary).resolve()
    output = Path(args.output).resolve()
    if not binary.is_file() or not os.access(binary, os.X_OK):
        raise RuntimeError("Build the history MySQL benchmark binary first")
    if output.exists():
        raise RuntimeError("Use a fresh --output file to preserve previous evidence")
    if args.samples_per_case < 1024 or args.samples_per_case > 65536 or args.samples_per_case % 1024:
        raise RuntimeError("--samples-per-case must be a multiple of 1024 in 1024..65536")
    if not 1 <= args.repetitions <= 10:
        raise RuntimeError("--repetitions must be in 1..10")
    for tool in (args.mysqld, args.mysql):
        if not shutil.which(tool):
            raise RuntimeError(f"Required installed tool missing: {tool}")
    version = subprocess.check_output([args.mysqld, "--no-defaults", "--version"], text=True, timeout=10).strip()
    if "Ver 8." not in version or "MariaDB" in version:
        raise RuntimeError("This measurement requires native real MySQL 8")
    output.parent.mkdir(parents=True, exist_ok=True)
    root = Path(tempfile.mkdtemp(prefix="powercommscada-capacity-"))
    server = None
    client = None
    bulk_only = getattr(args, "bulk_only", False)
    report = {"schemaVersion": 1, "complete": False, "label": args.label,
              "mysqldVersion": version, "binarySha256": digest(binary),
              "host": {"platform": platform.platform(), "cpuCount": os.cpu_count(),
                       "cpuInfo": Path("/proc/cpuinfo").read_text().split("\n\n")[0]
                       if Path("/proc/cpuinfo").is_file() else None},
              "parameters": {"samplesPerCase": args.samples_per_case,
                             "repetitions": args.repetitions,
                             "profile": "bulk-only" if bulk_only else "full",
                             "batchSizes": [64, 256, 1024] if bulk_only else [1, 64, 256, 1024],
                             "pointCounts": [1, 64, 1024]},
              "disposableInstance": True, "existingInstanceUsed": False}
    def phase(name):
        report["phase"] = name
        output.write_text(json.dumps(report, indent=2) + "\n")
        print(name, flush=True)
    try:
        phase("initializing")
        data = root / "data"
        data.mkdir()
        with (root / "initialize.log").open("w") as log:
            subprocess.run([args.mysqld, "--no-defaults", "--initialize-insecure", f"--datadir={data}"],
                           check=True, stdout=log, stderr=subprocess.STDOUT, timeout=180)
        with socket.socket() as reservation:
            reservation.bind(("127.0.0.1", 0))
            port = reservation.getsockname()[1]
        client = [args.mysql, "--no-defaults", f"--socket={root}/mysql.sock", "-uroot", "--batch", "--skip-column-names"]
        # Durability is intentionally enabled. TLS is disabled only on this
        # empty-password, private test instance, as in the COMMIT-loss fixtures.
        server_options = ["--bind-address=127.0.0.1", f"--port={port}", "--mysqlx=0", "--skip-ssl",
                          "--innodb-flush-log-at-trx-commit=1", "--sync-binlog=1", "--innodb-buffer-pool-size=134217728",
                          f"--socket={root}/mysql.sock", f"--pid-file={root}/mysql.pid", f"--log-error={root}/mysql.log"]
        server = subprocess.Popen([args.mysqld, "--no-defaults", f"--datadir={data}"] + server_options,
                                  stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        phase("starting")
        for _ in range(200):
            if server.poll() is not None:
                raise RuntimeError("Disposable MySQL failed to start")
            if subprocess.run(client + ["-e", "SELECT 1"], stdout=subprocess.DEVNULL,
                              stderr=subprocess.DEVNULL, timeout=5).returncode == 0:
                break
            time.sleep(.2)
        else:
            raise RuntimeError("Disposable MySQL startup timed out")
        database = "powercommscada_capacity_benchmark"
        phase("creating_database")
        subprocess.run(client + ["-e", f"CREATE DATABASE {database} CHARACTER SET utf8mb4 COLLATE utf8mb4_0900_as_cs"],
                       check=True, timeout=10)
        settings_sql = ("SELECT VERSION(),@@version_compile_machine,@@version_compile_os,@@transaction_isolation,"
                        "@@innodb_flush_log_at_trx_commit,@@sync_binlog,@@innodb_buffer_pool_size,"
                        "@@log_bin,@@innodb_page_size,@@max_allowed_packet,@@character_set_server,@@collation_server")
        settings = subprocess.check_output(client + ["-e", settings_sql], text=True, timeout=10).strip().split("\t")
        report["mysqlSettings"] = dict(zip(["version", "compileMachine", "compileOs", "transactionIsolation",
            "innodbFlushLogAtTrxCommit", "syncBinlog", "innodbBufferPoolSize", "logBin", "innodbPageSize",
            "maxAllowedPacket", "characterSetServer", "collationServer"], settings, strict=True))
        phase("preparing_benchmark")
        # Clear inherited test credentials. Both endpoints are created here.
        env = {key: value for key, value in os.environ.items() if not key.startswith("POWERCOMMSCADA_TEST_MYSQL_") and key != "MYSQL_PWD"}
        env.update(POWERCOMMSCADA_TEST_MYSQL_DATABASE=database,
                   POWERCOMMSCADA_TEST_MYSQL_PORT=str(port), POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION="1")
        env["QT_HASH_SEED"] = "0"
        # Keep executables in the workspace: /tmp may be mounted noexec.
        launch = output.parent / "mysql-benchmark-under-test"
        shutil.copy2(binary, launch)
        report["testEnvironment"] = {"QT_HASH_SEED": "0", "invocation": "copied to fixed-length disposable executable path"}
        benchmark_output = root / "benchmark.json"
        command = [str(launch), "--output", str(benchmark_output), "--samples-per-case", str(args.samples_per_case),
                   "--repetitions", str(args.repetitions)]
        if bulk_only:
            command.append("--bulk-only")
        started = time.monotonic()
        phase("measuring")
        with (root / "benchmark.log").open("w") as log:
            completed = subprocess.run(command, env=env, stdout=log, stderr=subprocess.STDOUT, timeout=args.timeout)
        report["processElapsedSeconds"] = time.monotonic() - started
        report["processExitCode"] = completed.returncode
        if completed.returncode != 0:
            raise RuntimeError("History benchmark failed: " + (root / "benchmark.log").read_text()[-2000:])
        report["benchmark"] = json.loads(benchmark_output.read_text())
        report["complete"] = report["benchmark"].get("complete") is True
        if not report["complete"]:
            raise RuntimeError("History benchmark output is incomplete")
        phase("measured")
    except Exception as error:
        report["error"] = str(error)
        report["primaryError"] = {"type": type(error).__name__, "message": str(error)}
        _persist_report(output, report)
        raise
    finally:
        report_saved = _finalize_instance(server, client, root, output, report)
    if not report_saved:
        raise RuntimeError("Final capacity report could not be saved; diagnostic report emitted to stderr")
    if not report["cleanupCompleted"]:
        raise RuntimeError("Capacity measurement finished but disposable instance cleanup is incomplete; inspect the saved report")
    print(json.dumps({"complete": report["complete"], "cleanupCompleted": report["cleanupCompleted"],
                      "output": str(output), "cases": len(report["benchmark"]["cases"])}), flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", required=True)
    parser.add_argument("--output", required=True)
    parser.add_argument("--label", default="unspecified")
    parser.add_argument("--samples-per-case", type=int, default=1024)
    parser.add_argument("--repetitions", type=int, default=1)
    parser.add_argument("--bulk-only", action="store_true", help="Measure batches 64/256/1024; skip batch size 1")
    parser.add_argument("--timeout", type=int, default=600)
    parser.add_argument("--mysqld", default="mysqld")
    parser.add_argument("--mysql", default="mysql")
    try:
        run(parser.parse_args())
    except (OSError, RuntimeError, ValueError, subprocess.SubprocessError) as error:
        parser.exit(1, f"Capacity MySQL benchmark failed: {error}\n")
