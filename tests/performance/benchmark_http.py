#!/usr/bin/env python3
"""Compare two private Linux SCADA binaries on HTTP/1.1 loopback, without a database.

Each round starts a fresh process. The client uses one outstanding GET per
connection. Its latency includes the local client event loop. This is a small
transport regression measurement, not a sizing result or a WebSocket test.
"""
import argparse
import asyncio
import hashlib
import json
import math
import os
from pathlib import Path
import platform
import socket
import subprocess
import tempfile
import time


HOST = "127.0.0.1"
CLIENTS = 24
WARM_UP = 50
REQUESTS_PER_CLIENT = 1000
CLOCK_TICKS = os.sysconf("SC_CLK_TCK")


def process_counters(pid):
    info = Path(f"/proc/{pid}/stat").read_text().rsplit(")", 1)[1].split()
    cpu = (int(info[11]) + int(info[12])) / CLOCK_TICKS
    for line in Path(f"/proc/{pid}/status").read_text().splitlines():
        if line.startswith("VmHWM:"):
            return cpu, int(line.split()[1])
    raise RuntimeError("VmHWM unavailable")


async def exchange(reader, writer, request):
    start = time.perf_counter_ns()
    writer.write(request)
    await writer.drain()
    header = await reader.readuntil(b"\r\n\r\n")
    if header.split(b" ", 2)[1] != b"200":
        raise RuntimeError("Expected HTTP 200")
    fields = dict(line.lower().split(b":", 1) for line in header.rstrip().split(b"\r\n")[1:])
    body = await reader.readexactly(int(fields[b"content-length"]))
    elapsed = time.perf_counter_ns() - start
    if json.loads(body).get("status") != "ok":
        raise RuntimeError("Service returned an unhealthy response")
    return elapsed


async def sample(pid, port):
    request = (f"GET /api/v1/health HTTP/1.1\r\nHost: {HOST}:{port}\r\n"
               "Connection: keep-alive\r\n\r\n").encode("ascii")
    connections = [await asyncio.open_connection(HOST, port) for _ in range(CLIENTS)]

    async def batch(count):
        async def run(reader, writer):
            return [await exchange(reader, writer, request) for _ in range(count)]
        return await asyncio.gather(*(run(*connection) for connection in connections))

    try:
        await batch(WARM_UP)
        cpu_start, _ = process_counters(pid)
        start = time.perf_counter()
        batches = await batch(REQUESTS_PER_CLIENT)
        duration = time.perf_counter() - start
        cpu_end, peak_kib = process_counters(pid)
        values = sorted(value for row in batches for value in row)
        return {
            "requests": len(values),
            "requestsPerSecond": round(len(values) / duration, 2),
            "latencyUs": {f"p{p}": values[math.ceil(len(values) * p / 100) - 1] / 1000
                          for p in (50, 95, 99)},
            "serverCpuSeconds": round(cpu_end - cpu_start, 3),
            "serverCpuPercent": round(100 * (cpu_end - cpu_start) / duration, 2),
            "serverPeakRssKiB": peak_kib,
        }
    finally:
        for _, writer in connections:
            writer.close()


async def measure(executable):
    with tempfile.TemporaryDirectory(prefix="scada-http-") as temp:
        with socket.socket() as listener:
            listener.bind((HOST, 0))
            port = listener.getsockname()[1]
        config = Path(temp) / "server.json"
        config.write_text(json.dumps({"schemaVersion": 1, "http": {"listenAddress": HOST, "port": port}}))
        env = {k: v for k, v in os.environ.items() if not k.startswith(("POWERCOMM", "MYSQL_"))}
        with subprocess.Popen([str(executable), "--config", str(config)], cwd=temp, env=env,
                              stdout=subprocess.DEVNULL) as process:
            try:
                for _ in range(200):
                    if process.poll() is not None:
                        raise RuntimeError(f"Server exited at startup with {process.returncode}")
                    try:
                        _, writer = await asyncio.open_connection(HOST, port)
                    except ConnectionRefusedError:
                        await asyncio.sleep(0.05)
                    else:
                        writer.close()
                        await writer.wait_closed()
                        break
                else:
                    raise RuntimeError("Server startup timed out")
                result = await asyncio.wait_for(sample(process.pid, port), timeout=90)
            finally:
                process.terminate()
                try:
                    process.wait(timeout=10)
                except subprocess.TimeoutExpired:
                    process.kill()
                    raise
            if process.returncode:
                raise RuntimeError(f"Server exit code {process.returncode}")
            return result


async def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("baseline", type=Path)
    parser.add_argument("candidate", type=Path)
    args = parser.parse_args()
    programs = {name: path.resolve(strict=True) for name, path in vars(args).items()}
    results = {
        "os": platform.platform(), "python": platform.python_version(), "cores": os.cpu_count(),
        "clients": CLIENTS, "warmupPerClient": WARM_UP,
        "sha256": {name: hashlib.sha256(path.read_bytes()).hexdigest() for name, path in programs.items()},
        "runs": [],
    }
    for attempt in range(3):
        for name in (reversed(programs) if attempt % 2 else programs):
            sample_result = await measure(programs[name])
            results["runs"].append({"binary": name, "round": attempt + 1, **sample_result})
    print(json.dumps(results, indent=2))


if __name__ == "__main__":
    asyncio.run(main())
