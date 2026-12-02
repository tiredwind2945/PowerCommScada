#!/usr/bin/env python3
"""Run the formal IEC 104 restart fixture on loopback with a disposable MySQL datadir."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import signal
import socket
import subprocess
import tempfile
import time


DATABASE = "powercommscada_runtime_bundle_profile"
MEMORY_GUARD_KIB = 2 * 1024 * 1024


def available_kib():
    for line in Path("/proc/meminfo").read_text().splitlines():
        if line.startswith("MemAvailable:"):
            return int(line.split()[1])
    raise RuntimeError("MemAvailable missing from /proc/meminfo")


def process_sample(pid):
    try:
        status = Path(f"/proc/{pid}/status").read_text().splitlines()
        return {line.split(":")[0]: int(line.split()[1]) for line in status
                if line.startswith(("VmRSS:", "VmHWM:"))}
    except (OSError, ValueError):
        return {}


def child_pids(pid):
    children = set()
    try:
        for task in Path(f"/proc/{pid}/task").iterdir():
            children.update(int(n) for n in (task / "children").read_text().split())
    except OSError:
        pass
    return children


def fixture_environment(env, args, forward, timeline, port):
    return dict(
        env,
        POWERCOMMSCADA_TEST_MYSQL_DATABASE=DATABASE,
        POWERCOMMSCADA_TEST_MYSQL_PORT=str(port),
        POWERCOMMSCADA_TEST_MYSQL_HOST="127.0.0.1",
        POWERCOMMSCADA_TEST_MYSQL_USERNAME="root",
        POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION="1",
        POWERCOMMSCADA_REQUIRE_QMYSQL="1",
        POWERCOMMSCADA_TEST_TRACE_ACTIVATION_STOP="1",
        POWERCOMMSCADA_TEST_RESTART_TIMELINE=str(timeline),
        POWERCOMMSCADA_TEST_RESTART_POINTS="4" if args.small else "200000",
        POWERCOMMSCADA_TEST_RESTART_MATRIX="1" if args.restart_matrix else "0",
        POWERCOMMSCADA_TEST_SETUP_REAUTH_MS=str(args.setup_reauthorization_ms),
        POWERCOMMSCADA_TEST_FORWARD_EXECUTABLE=str(forward),
        POWERCOMM_IEC104_BATCH_INPUT="0",
        POWERCOMM_IEC104_BATCH_OUTPUT=str(args.batch_output),
        LD_PRELOAD="/lib/x86_64-linux-gnu/libjemalloc.so.2",
        MALLOC_CONF="background_thread:true,dirty_decay_ms:5000,muzzy_decay_ms:5000",
        QTEST_FUNCTION_TIMEOUT="3000000",
    )


def stop_fixture(test):
    try:
        os.killpg(test.pid, signal.SIGTERM)
    except ProcessLookupError:
        pass
    try:
        test.wait(timeout=8)
    except subprocess.TimeoutExpired:
        os.killpg(test.pid, signal.SIGKILL)
        test.wait()


def stop_mysql(server, client, ready, env):
    if ready:
        try:
            subprocess.run(client + ["-e", "SHUTDOWN"], env=env, stdout=subprocess.DEVNULL,
                           stderr=subprocess.DEVNULL, timeout=10)
        except subprocess.SubprocessError:
            pass
    try:
        server.wait(timeout=20)
    except subprocess.TimeoutExpired:
        server.kill()
        server.wait()


def checksum(path):
    digest = hashlib.sha256()
    with path.open("rb") as binary:
        for block in iter(lambda: binary.read(1024 * 1024), b""):
            digest.update(block)
    return digest.hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source", required=True, type=Path)
    parser.add_argument("--test", required=True, type=Path)
    parser.add_argument("--forward", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--small", action="store_true", help="Use the four-point publication fixture")
    parser.add_argument("--restart-matrix", action="store_true",
                        help="Compare serial and batch output on two restarts of one applied project")
    parser.add_argument("--setup-reauthorization-ms", type=int, choices=(120000, 600000), default=120000)
    parser.add_argument("--batch-output", type=int, choices=(0, 1), default=0)
    args = parser.parse_args()
    source = args.source.resolve(strict=True)
    integration = args.test.resolve(strict=True)
    forward = args.forward.resolve(strict=True)
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=False)

    minimum = initial = available_kib()
    if initial < 6 * 1024 * 1024:
        raise SystemExit("Less than 6 GiB available before start")
    started = time.monotonic()
    test = server = None
    rc, reason, mysql_ready = 1, "", False
    excluded = ("MYSQL_", "POWERCOMM", "QTEST_", "LD_PRELOAD", "MALLOC_CONF")
    env = {k: v for k, v in os.environ.items() if not k.startswith(excluded)}
    env["QT_LOGGING_RULES"] = "powercomm.comm.packet.*=false"

    with (tempfile.TemporaryDirectory(prefix="powercommscada-gi-profile-") as temporary,
          (output / "formal.log").open("w") as log,
          (output / "resources.jsonl").open("w") as samples):
        tmp = Path(temporary)
        data = tmp / "mysql"
        data.mkdir()
        local_socket = tmp / "mysql.sock"
        mysql = ["/usr/sbin/mysqld", "--no-defaults", f"--datadir={data}"]
        client = ["/usr/bin/mysql", "--no-defaults", f"--socket={local_socket}", "-uroot"]
        try:
            subprocess.run(mysql + ["--initialize-insecure"], env=env, check=True, stdout=log,
                           stderr=subprocess.STDOUT, timeout=180)
            with socket.socket() as sock:
                sock.bind(("127.0.0.1", 0))
                port = sock.getsockname()[1]
            server = subprocess.Popen(mysql + [
                "--bind-address=127.0.0.1", f"--port={port}", "--mysqlx=0", f"--socket={local_socket}",
                f"--pid-file={tmp / 'mysql.pid'}", f"--log-error={tmp / 'mysqld.log'}",
                "--innodb-buffer-pool-size=128M", "--max-allowed-packet=256M",
            ], env=env, stdout=log, stderr=subprocess.STDOUT)
            deadline = time.monotonic() + 60
            while time.monotonic() < deadline and server.poll() is None:
                if available_kib() < MEMORY_GUARD_KIB:
                    raise RuntimeError("memory guard during startup")
                probe = subprocess.run(client + ["-e", "SELECT 1"], env=env, stdout=subprocess.DEVNULL,
                                       stderr=subprocess.DEVNULL, timeout=3)
                if probe.returncode == 0:
                    mysql_ready = True
                    break
                time.sleep(0.2)
            if not mysql_ready:
                raise RuntimeError("disposable MySQL unavailable")
            sql = f"CREATE DATABASE {DATABASE} CHARACTER SET utf8mb4 COLLATE utf8mb4_0900_as_cs"
            subprocess.run(client + ["-e", sql], env=env, stdout=log, stderr=subprocess.STDOUT,
                           check=True, timeout=10)
            row = "two-partitions" if args.small else "200000-points-80-compact-output"
            test = subprocess.Popen(
                [str(integration), f"formalPartitionPublication:{row}"], cwd=source,
                env=fixture_environment(env, args, forward, output / "timeline.jsonl", port),
                stdout=log, stderr=subprocess.STDOUT, start_new_session=True,
            )
            while test.poll() is None:
                now = time.monotonic()
                current = available_kib()
                minimum = min(minimum, current)
                record = {"monoUs": int(now * 1e6), "availableKiB": current, "mysql": process_sample(server.pid),
                          "fixture": process_sample(test.pid),
                          "children": {pid: process_sample(pid) for pid in child_pids(test.pid)}}
                samples.write(json.dumps(record) + "\n")
                samples.flush()
                if current < MEMORY_GUARD_KIB:
                    raise RuntimeError("available memory below 2 GiB")
                if now - started > 3000:
                    raise RuntimeError("elapsed time above 50 minutes")
                time.sleep(2)
            rc = test.wait()
        except Exception as exc:
            reason = str(exc)
        finally:
            if test:
                stop_fixture(test)
            if server and server.poll() is None:
                stop_mysql(server, client, mysql_ready, env)
            if reason:
                log.write(f"\nRUNNER {reason}\n")
    summary = {
        "exitCode": rc, "runnerError": reason, "elapsedSeconds": round(time.monotonic() - started, 3),
        "initialAvailableKiB": initial, "minimumAvailableKiB": minimum, "memoryGuardKiB": MEMORY_GUARD_KIB,
        "source": str(source), "inputBatch": 0, "outputBatch": args.batch_output, "restartMatrix": args.restart_matrix,
        "setupReauthorizationMs": args.setup_reauthorization_ms, "smallFixture": args.small,
        "testSha256": checksum(integration), "forwardSha256": checksum(forward),
        "allocator": "jemalloc (test and Forward)", "mysqlDatadirRemoved": True,
    }
    (output / "run.json").write_text(json.dumps(summary, indent=2) + "\n")
    return rc or int(bool(reason))


if __name__ == "__main__":
    raise SystemExit(main())
