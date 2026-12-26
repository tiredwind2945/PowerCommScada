#!/usr/bin/env python3
"""Black-box management tests against an isolated real Forwarder process.

Run after building the service and Web:
  python3 tests/forward/management_api_test.py --executable .build/linux/server/forward/powercomm-forwarderd
TLS tests use the openssl command to issue temporary loopback certificates.
Every test owns its process, data,
Web fixture, and ephemeral loopback ports; no existing service is contacted.
"""
from __future__ import annotations

import argparse
import base64
import copy
from datetime import datetime, timedelta
import hashlib
import http.client
import json
import os
from pathlib import Path
import re
import shutil
import signal
import socket
import ssl
import stat
import struct
import subprocess
import sys
import tempfile
import threading
import time
import unittest
from urllib.parse import urlencode

ROOT = Path(__file__).resolve().parents[2]
EXECUTABLE = ROOT / ".build/linux/server/forward/powercomm-forwarderd"
WEB_ROOT = ROOT / "tests/forward/web-fixture"


def available_port():
    with socket.socket() as probe:
        probe.bind(("127.0.0.1", 0))
        return probe.getsockname()[1]


def server_project(empty, port, name="HTTP integration server"):
    project = copy.deepcopy(empty)
    project["channels"] = [{
        "id": "server-1", "name": name, "enabled": True,
        "protocol": 0, "role": 1, "qualityLossPolicy": 0,
        "config": {"type": "iec104-server", "listenAddress": "127.0.0.1",
                   "port": port, "commonAddress": 1, "maximumConnections": 4,
                   "independentSessions": False, "interrogationEnabled": True,
                   "clockSynchronizationEnabled": True},
    }]
    return project


class OwnedService:
    def __init__(self, directory, web_root):
        self.directory = Path(directory)
        self.data = self.directory / "data"
        self.web_root = Path(web_root)
        self.log_path = self.directory / "service.log"
        self.process = None
        self.log_handle = None
        self.port = None
        self.token = None
        self.tls = None

    def log(self):
        text = self.log_path.read_text(errors="replace") if self.log_path.exists() else ""
        return text.replace(self.token, "<test-token>") if self.token else text

    def start(self, *, certificate=None, key=None):
        extra = []
        self.tls = None
        if certificate:
            self.tls = ssl.create_default_context(cafile=str(certificate))
            extra = ["--management-cert", str(certificate), "--management-key", str(key)]
        self.log_handle = self.log_path.open("wb")
        self.process = subprocess.Popen(
            [str(EXECUTABLE), "--management-port", "0", "--data-dir", str(self.data),
             "--web-root", str(self.web_root), *extra],
            cwd=ROOT, stdin=subprocess.DEVNULL, stdout=self.log_handle,
            stderr=subprocess.STDOUT,
            env={**os.environ, **getattr(self, "environment", {})},
        )
        deadline = time.monotonic() + 12
        while time.monotonic() < deadline:
            if self.process.poll() is not None:
                raise AssertionError(f"Forwarder exited at startup ({self.process.returncode}):\n{self.log()}")
            match = re.search(r"Management listening on 127\.0\.0\.1 (\d+)", self.log())
            if match:
                self.port = int(match.group(1))
                self.token = (self.data / "management.token").read_text().strip()
                return
            time.sleep(0.04)
        raise AssertionError(f"Forwarder did not become ready:\n{self.log()}")

    def stop(self):
        if self.process is None:
            return
        if self.process.poll() is None:
            self.process.terminate()
            try:
                self.process.wait(timeout=20)
            except subprocess.TimeoutExpired:
                self.process.kill()
                self.process.wait(timeout=5)
                raise AssertionError(f"Owned Forwarder did not stop gracefully:\n{self.log()}")
        if self.log_handle:
            self.log_handle.close()
            self.log_handle = None
        return self.process.returncode

    def request(self, path, method="GET", body=None, authenticated=True, headers=None):
        request_headers = {"Accept": "application/json"}
        if authenticated:
            request_headers["Authorization"] = f"Bearer {self.token}"
        if body is not None:
            request_headers["Content-Type"] = "application/json"
            body = json.dumps(body, ensure_ascii=False).encode("utf-8")
        request_headers.update(headers or {})
        connection = (http.client.HTTPSConnection("127.0.0.1", self.port, timeout=5, context=self.tls)
                      if self.tls else http.client.HTTPConnection("127.0.0.1", self.port, timeout=5))
        try:
            connection.request(method, path, body=body, headers=request_headers)
            response = connection.getresponse()
            payload = response.read()
            return response.status, dict(response.getheaders()), payload
        finally:
            connection.close()

    def raw(self, request):
        with socket.create_connection(("127.0.0.1", self.port), timeout=5) as connection:
            connection.sendall(request)
            chunks = []
            while True:
                try:
                    chunk = connection.recv(65536)
                except ConnectionResetError:
                    break
                if not chunk:
                    break
                chunks.append(chunk)
        response = b"".join(chunks)
        if b"\r\n\r\n" not in response:
            raise AssertionError(f"No complete HTTP error response: {response[:200]!r}")
        header, body = response.split(b"\r\n\r\n", 1)
        return int(header.split(b" ", 2)[1]), body

    def websocket(self, ticket):
        connection = socket.create_connection(("127.0.0.1", self.port), timeout=5)
        if self.tls:
            connection = self.tls.wrap_socket(connection, server_hostname="127.0.0.1")
        scheme = "https" if self.tls else "http"
        key = base64.b64encode(os.urandom(16)).decode()
        request = (
            f"GET /api/v1/events?ticket={ticket} HTTP/1.1\r\n"
            f"Host: 127.0.0.1:{self.port}\r\n"
            f"Origin: {scheme}://127.0.0.1:{self.port}\r\n"
            "Connection: Upgrade\r\nUpgrade: websocket\r\n"
            f"Sec-WebSocket-Key: {key}\r\nSec-WebSocket-Version: 13\r\n\r\n"
        ).encode()
        connection.sendall(request)
        response = b""
        while b"\r\n\r\n" not in response:
            data = connection.recv(65536)
            if not data:
                connection.close()
                raise AssertionError("WebSocket handshake closed without response")
            response += data
        head, buffered = response.split(b"\r\n\r\n", 1)
        status = int(head.split(b" ", 2)[1])
        if status != 101:
            connection.close()
            return status, None
        headers = dict(line.decode().split(": ", 1) for line in head.split(b"\r\n")[1:])
        accept = base64.b64encode(hashlib.sha1((key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11").encode()).digest()).decode()
        actual = {name.lower(): value for name, value in headers.items()}["sec-websocket-accept"]
        if actual != accept:
            connection.close()
            raise AssertionError("Invalid WebSocket accept proof")
        return status, WebSocketReader(connection, buffered)


class WebSocketReader:
    def __init__(self, connection, buffered):
        self.connection = connection
        self.buffer = buffered

    def close(self):
        self.connection.close()

    def read(self, length):
        while len(self.buffer) < length:
            chunk = self.connection.recv(65536)
            if not chunk:
                raise AssertionError("WebSocket closed before a complete frame")
            self.buffer += chunk
        output, self.buffer = self.buffer[:length], self.buffer[length:]
        return output

    def event(self):
        first, second = self.read(2)
        if first & 0x0F != 1 or not first & 0x80 or second & 0x80:
            raise AssertionError(f"Expected one unmasked text frame, got opcode {first & 0x0F}")
        length = second & 0x7F
        if length == 126:
            length = struct.unpack("!H", self.read(2))[0]
        elif length == 127:
            length = struct.unpack("!Q", self.read(8))[0]
        if length > 65536:
            raise AssertionError("Unexpected oversized event frame")
        return json.loads(self.read(length))


class ManagementApiTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if not EXECUTABLE.is_file():
            raise FileNotFoundError(f"Build the real service first: {EXECUTABLE}")
        if not (WEB_ROOT / "index.html").is_file():
            raise FileNotFoundError(f"Build the Web assets first: {WEB_ROOT}")

    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix="forwarder-management-test-")
        self.addCleanup(self.temp.cleanup)
        self.directory = Path(self.temp.name)
        self.web_root = self.directory / "web"
        shutil.copytree(WEB_ROOT, self.web_root)
        self.service = OwnedService(self.directory, self.web_root)
        self.addCleanup(self.service.stop)
        self.service.start()

    def api(self, path, method="GET", body=None, status=200, **kwargs):
        actual, headers, raw = self.service.request(path, method, body, **kwargs)
        self.assertEqual(actual, status, f"{method} {path}: {raw.decode(errors='replace')}\n{self.service.log()}")
        self.assertIn("application/json", headers["Content-Type"])
        payload = json.loads(raw)
        if status >= 400:
            self.assertTrue(payload["error"]["code"])
            self.assertTrue(payload["error"]["message"])
            self.assertTrue(payload["error"]["traceId"])
            return payload["error"]
        return payload["data"]

    def wait_for(self, callback, predicate, timeout=8):
        deadline = time.monotonic() + timeout
        last = None
        while time.monotonic() < deadline:
            self.assertIsNone(self.service.process.poll(), self.service.log())
            last = callback()
            if predicate(last):
                return last
            time.sleep(0.08)
        self.fail(f"Timed out waiting for state; last={last!r}\n{self.service.log()}")

    def save(self, project):
        current = self.api("/api/v1/config")
        return self.api("/api/v1/config/draft", "PUT", {"expectedRevision": current["draftRevision"], "project": project})

    def validate(self, revision):
        result = self.api("/api/v1/config/validate", "POST", {"revision": revision})
        self.assertTrue(result["valid"])
        self.assertEqual(result["revision"], revision)

    def apply(self, revision, expected=None, succeeded=True):
        operation = self.api("/api/v1/config/apply", "POST", {"revision": revision, "expectedActiveRevision": expected}, status=202)
        return self.wait_operation(operation["operationId"], succeeded)

    def wait_operation(self, operation_id, succeeded=True):
        result = self.wait_for(lambda: self.api(f"/api/v1/operations/{operation_id}"), lambda item: item["state"] != "running", timeout=38)
        self.assertEqual(result["state"], "succeeded" if succeeded else "failed", result)
        if not succeeded:
            self.assertTrue(result["error"]["message"])
        return result

    def activate_server(self):
        project = server_project(self.api("/api/v1/config")["project"], available_port())
        draft = self.save(project)
        self.validate(draft["draftRevision"])
        self.apply(draft["draftRevision"])
        return project, draft["draftRevision"]

    @unittest.skipUnless(sys.platform.startswith("linux"), "systemd notification is Linux-only")
    def test_systemd_ready_watchdog_and_controlled_stop(self):
        self.service.stop()
        with socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM) as notifier:
            notifier.bind(str(self.directory / "notify.sock"))
            notifier.settimeout(2)
            self.service.environment = {"NOTIFY_SOCKET": str(self.directory / "notify.sock"),
                                        "WATCHDOG_USEC": "150000", "WATCHDOG_PID": ""}
            self.service.start()
            messages = [notifier.recv(1024), notifier.recv(1024), notifier.recv(1024)]
            self.assertTrue(any(b"READY=1" in message for message in messages))
            self.assertGreaterEqual(sum(b"WATCHDOG=1" in message for message in messages), 2)
            os.kill(self.service.process.pid, signal.SIGSTOP)
            try:
                notifier.settimeout(0.15)
                # Drain notifications already sent before the stop reached the process.
                while True:
                    try: notifier.recv(1024)
                    except socket.timeout: break
                with self.assertRaises(socket.timeout): notifier.recv(1024)
            finally:
                os.kill(self.service.process.pid, signal.SIGCONT)
            notifier.settimeout(2)
            self.assertIn(b"WATCHDOG=1", notifier.recv(1024))
            self.assertEqual(self.service.stop(), 0)
            remaining=[]
            while not any(b"STOPPING=1" in message for message in remaining):
                remaining.append(notifier.recv(1024))

    def test_token_authentication_and_health(self):
        token_file = self.service.data / "management.token"
        self.assertGreaterEqual(len(self.service.token), 32)
        self.assertEqual(stat.S_IMODE(token_file.stat().st_mode), 0o600)
        self.assertEqual(stat.S_IMODE(self.service.data.stat().st_mode), 0o700)
        self.assertEqual(self.api("/api/v1/health/live", authenticated=False)["status"], "live")
        self.api("/api/v1/system", status=401, authenticated=False)
        self.api("/api/v1/system", status=401, headers={"Authorization": "Bearer invalid-token"})
        system = self.api("/api/v1/system")
        self.assertEqual(system["apiVersion"], "1")
        self.assertEqual(system["mode"], "standalone")
        self.assertIsNone(system["activeRevision"])
        self.assertEqual(system["channelCount"], 0)

    def test_config_status_has_metadata_without_project_and_tracks_revisions(self):
        self.api("/api/v1/config/status", status=401, authenticated=False)
        for stage in ("initial", "saved", "validated", "applied"):
            with self.subTest(stage=stage):
                complete = self.api("/api/v1/config")
                metadata = self.api("/api/v1/config/status")
                self.assertNotIn("project", metadata)
                self.assertEqual(metadata, {key: value for key, value in complete.items() if key != "project"})
                self.assertEqual(self.api("/api/v1/system")["configurationState"], metadata["state"])
            if stage == "initial":
                project = complete["project"]
                project["points"] = [{"id": "large-draft-point", "name": "A" * 512,
                                      "kind": 0, "valueType": 0, "description": "B" * 65536, "unit": ""}]
                revision = self.save(project)["draftRevision"]
            elif stage == "saved":
                self.validate(revision)
            elif stage == "validated":
                self.apply(revision)
        status, _, raw = self.service.request("/api/v1/config/status")
        self.assertEqual(status, 200)
        self.assertLess(len(raw), 2048)

    def test_points_filter_current_quality_channels_search_and_sorted_pagination(self):
        with socket.socket() as source:
            source.bind(("127.0.0.1", 0)); source.listen(1); source.settimeout(0.2)
            stopped = threading.Event()
            refresh_samples = threading.Event()
            failures = []

            def emit_samples():
                try:
                    while not stopped.is_set():
                        try:
                            connection, _ = source.accept()
                            break
                        except socket.timeout:
                            continue
                    else:
                        return
                    with connection:
                        connection.settimeout(0.2)
                        buffered = b""
                        next_sequence = 0

                        def send_samples():
                            nonlocal next_sequence
                            for ioa, quality in enumerate((0, 0x80, 0x40), start=1):
                                asdu = bytes((1, 1, 3, 0, 1, 0, ioa, 0, 0, quality))
                                connection.sendall(bytes((0x68, 4 + len(asdu))) + struct.pack("<HH", next_sequence * 2, 0) + asdu)
                                next_sequence += 1

                        while not stopped.is_set():
                            try:
                                chunk = connection.recv(1024)
                            except socket.timeout:
                                if refresh_samples.is_set():
                                    refresh_samples.clear(); send_samples()
                                continue
                            if not chunk:
                                return
                            buffered += chunk
                            while len(buffered) >= 2 and len(buffered) >= buffered[1] + 2:
                                length = buffered[1] + 2
                                frame, buffered = buffered[:length], buffered[length:]
                                if frame[2:6] == b"\x07\0\0\0":
                                    connection.sendall(b"\x68\x04\x0b\0\0\0")
                                    send_samples()
                                elif frame[2:6] == b"\x43\0\0\0":
                                    connection.sendall(b"\x68\x04\x83\0\0\0")
                except Exception as error:
                    if not stopped.is_set():
                        failures.append(error)

            worker = threading.Thread(target=emit_samples, daemon=True)
            worker.start()
            try:
                body = dict(remoteAddress="127.0.0.1", remotePort=source.getsockname()[1], remoteCommonAddress=1,
                            listenAddress="127.0.0.1", listenPort=available_port(), localCommonAddress=1,
                            pointsCsv="id,name,type,inputIoa,outputIoa\n"
                                      "p-z,Zulu alpha,1,1,1001\np-a,Alpha valve,1,2,1002\n"
                                      "p-m,Älpha status,1,3,1003\np-u,Unknown alpha,1,4,1004\n"
                                      "p-literal,100% + literal,1,5,1005\n")
                project = self.api("/api/v1/config/iec104-preview", "POST", body)["project"]
                project["channels"][0]["config"]["automaticGeneralInterrogation"] = False
                project["bindings"] = [binding for binding in project["bindings"]
                                       if binding["channelId"] == "input" or binding["pointId"] in ("p-z", "p-a", "p-m")]
                revision = self.save(project)["draftRevision"]
                self.validate(revision); self.apply(revision)
                self.wait_for(lambda: self.api("/api/v1/points"),
                              lambda page: sum(item["current"] is not None for item in page["items"]) == 3)
                self.assertFalse(failures, failures)
                for quality, expected in (("good", ["p-z"]), ("bad", ["p-a"]), ("suspect", ["p-m"]),
                                          ("unobserved", ["p-literal", "p-u"])):
                    page = self.api("/api/v1/points?" + urlencode(dict(quality=quality, sort="id")))
                    self.assertEqual([item["id"] for item in page["items"]], expected)
                    self.assertEqual(page["total"], len(expected))
                page = self.api("/api/v1/points?q=ALPHA&channelId=input&quality=unobserved")
                self.assertEqual([item["id"] for item in page["items"]], ["p-u"])
                self.assertEqual(self.api("/api/v1/points?channelId=output")["total"], 3)
                self.assertEqual(self.api("/api/v1/points?channelId=missing")["total"], 0)
                page = self.api("/api/v1/points?q=alpha&sort=name&order=desc&offset=1&limit=1")
                self.assertEqual(page["total"], 3)
                self.assertEqual([item["id"] for item in page["items"]], ["p-u"])
                self.assertEqual(self.api("/api/v1/points?q=alpha&offset=8")["items"], [])
                for text, expected in (("ÄLPHA", "p-m"), ("100% + literal", "p-literal")):
                    page = self.api("/api/v1/points?" + urlencode({"q": text}))
                    self.assertEqual([item["id"] for item in page["items"]], [expected])
                baseline = self.wait_for(lambda: self.api("/api/v1/metrics"), lambda item: item["status"] == "measured")
                refresh_samples.set()
                metrics = self.wait_for(lambda: self.api("/api/v1/metrics"),
                                        lambda item: int(item["counters"]["receivedPoints"]) >= int(baseline["counters"]["receivedPoints"]) + 3
                                        and item["rates"] and item["rates"]["receivedPointsPerSecond"] > 0)
                self.assertGreater(metrics["rates"]["receivedBytesPerSecond"], 0)
                self.assertEqual(metrics["runtimeEpoch"], baseline["runtimeEpoch"])
                self.assertEqual(metrics["targetWindowMs"], 10000)
                self.assertGreater(metrics["elapsedWindowMs"], 0)
                current = self.wait_for(lambda: self.api("/api/v1/metrics"), lambda item: item["sampleAgeMs"] < 100)
                for _ in range(8):
                    repeated = self.api("/api/v1/metrics")
                    for key in ("sampledAt", "runtimeEpoch", "elapsedWindowMs", "counters", "rates"):
                        self.assertEqual(repeated[key], current[key])
                channel = self.api("/api/v1/channels")["items"][0]["statistics"]
                self.assertEqual(channel["queueCapacity"], 256)
                self.assertIsInstance(channel["rates"], dict)
                self.assertEqual(channel["rateWindowMs"], current["elapsedWindowMs"])
            finally:
                stopped.set(); worker.join(timeout=2)

    def test_metrics_ready_and_runtime_epochs_follow_actual_instances(self):
        self.api("/api/v1/metrics", status=401, authenticated=False)
        for query in ("windowMs=1000", "limit=0", "offset=bad"):
            self.assertEqual(self.api("/api/v1/metrics?" + query, status=400)["code"], "INVALID_QUERY")
        initial = self.api("/api/v1/metrics")
        self.assertEqual(initial["status"], "no-runtime")
        self.assertIsNone(initial["rates"])
        self.assertEqual(initial["queue"], dict(queued="0", inFlight="0", capacity="0", utilization=None))
        empty = self.api("/api/v1/config")
        self.validate(empty["draftRevision"]); self.apply(empty["draftRevision"])
        idle = self.api("/api/v1/metrics")
        self.assertEqual(idle["runtimeState"], "ready")
        self.assertEqual(idle["status"], "idle")
        self.assertIsNone(idle["rates"])
        self.assertGreater(int(idle["runtimeEpoch"]), int(initial["runtimeEpoch"]))
        project = server_project(empty["project"], available_port())
        project["channels"][0]["enabled"] = False
        disabled = self.save(project)["draftRevision"]
        self.validate(disabled); self.apply(disabled, empty["draftRevision"])
        self.assertEqual(self.api("/api/v1/metrics")["queue"]["capacity"], "0")
        self.assertIsNone(self.api("/api/v1/metrics")["rates"])
        project["channels"][0]["enabled"] = True
        running = self.save(project)["draftRevision"]
        self.validate(running); self.apply(running, disabled)
        warmup = self.api("/api/v1/metrics")
        self.assertEqual(warmup["status"], "warmup")
        self.assertIsNone(warmup["rates"])
        measured = self.wait_for(lambda: self.api("/api/v1/metrics"), lambda item: item["status"] == "measured")
        self.assertTrue(all(rate == 0 for rate in measured["rates"].values()))
        self.assertEqual(measured["queue"], dict(queued="0", inFlight="0", capacity="256", utilization=0))
        self.api("/api/v1/channels/server-1/commands", "POST", {"command": "restart"}, status=202)
        self.wait_for(lambda: self.api("/api/v1/channels")["items"][0], lambda item: item["state"] == "running")
        self.assertEqual(self.api("/api/v1/metrics")["runtimeEpoch"], measured["runtimeEpoch"])
        with socket.socket() as occupied:
            occupied.bind(("127.0.0.1", 0)); occupied.listen(1)
            invalid_runtime = server_project(project, occupied.getsockname()[1])
            draft = self.save(invalid_runtime)["draftRevision"]
            self.validate(draft); self.apply(draft, running, succeeded=False)
            self.assertEqual(self.api("/api/v1/metrics")["runtimeEpoch"], measured["runtimeEpoch"])
        operation = self.api("/api/v1/config/rollback", "POST", {"expectedActiveRevision": running}, status=202)
        self.wait_operation(operation["operationId"])
        rollback = self.api("/api/v1/metrics")
        self.assertEqual(rollback["activeRevision"], disabled)
        self.assertEqual(rollback["status"], "idle")
        self.assertGreater(int(rollback["runtimeEpoch"]), int(measured["runtimeEpoch"]))
        self.service.stop(); self.service.start()
        restored = self.api("/api/v1/metrics")
        self.assertNotEqual(restored["serviceInstanceId"], rollback["serviceInstanceId"])
        self.assertEqual(restored["status"], "idle")

    def test_iec104_csv_preview_is_validated_and_does_not_change_revisions(self):
        before = self.api("/api/v1/config")
        body = dict(remoteAddress="127.0.0.1", remotePort=2404, remoteCommonAddress=1,
                    listenAddress="127.0.0.1", listenPort=2405, localCommonAddress=2,
                    pointsCsv='id,name,type,inputIoa,outputIoa\r\np1,"name, with ""quote""",1,1,1001\r\np2,测量,13,2,1002\r\n')
        preview = self.api("/api/v1/config/iec104-preview", "POST", body)
        self.assertEqual(preview["pointCount"], 2)
        self.assertEqual(preview["project"]["points"][0]["name"], 'name, with "quote"')
        self.assertEqual(len(preview["project"]["bindings"]), 4)
        self.assertEqual(self.api("/api/v1/config"), before)
        draft = self.save(preview["project"])
        self.validate(draft["draftRevision"])
        for invalid in ["", "wrong,header", 'id,name,type,inputIoa,outputIoa\np1,a,1,1,1\np1,b,1,2,2',
                        'id,name,type,inputIoa,outputIoa\np1,a,30,1,1',
                        'id,name,type,inputIoa,outputIoa\np1,a,1,16777216,1',
                        'id,name,type,inputIoa,outputIoa\np1,"unfinished,1,1,1']:
            with self.subTest(csv=invalid):
                self.api("/api/v1/config/iec104-preview", "POST", {**body, "pointsCsv": invalid}, status=422)
        self.api("/api/v1/config/iec104-preview", "POST", {**body, "remotePort": 1.5}, status=422)
        self.assertEqual(self.api("/api/v1/config")["draftRevision"], draft["draftRevision"])

    def test_iec104_acquisition_only_preview_has_no_output_and_preserves_draft(self):
        before = self.api("/api/v1/config")
        body = dict(remoteAddress="127.0.0.1", remotePort=2404, remoteCommonAddress=1,
                    acquisitionOnly=True, pointsCsv='id,name,type,inputIoa\np1,开关,1,1\np2,电压,13,2\n')
        preview = self.api("/api/v1/config/iec104-preview", "POST", body)
        project = preview["project"]
        self.assertEqual(preview["pointCount"], 2)
        self.assertEqual([channel["id"] for channel in project["channels"]], ["input"])
        self.assertEqual(len(project["bindings"]), 2)
        self.assertTrue(all(binding["channelId"] == "input" for binding in project["bindings"]))
        self.assertEqual(project.get("forwardRules", []), [])
        self.assertEqual(project.get("mappingGroups", []), [])
        self.assertEqual(self.api("/api/v1/config"), before)
        self.api("/api/v1/config/iec104-preview", "POST", {**body, "acquisitionOnly": "true"}, status=422)
        draft = self.save(project)
        self.validate(draft["draftRevision"])

    def test_patrol_udp_preview_persists_and_rejects_missing_or_invalid_extension(self):
        body = dict(remoteAddress="127.0.0.1", remotePort=2404, remoteCommonAddress=1,
                    udpForward=True, udpRemoteAddress="127.0.0.1", udpRemotePort=9300, stationId=0,
                    pointsCsv="id,name,type,inputIoa,monitorIndex\np1,开关,1,1,0\np2,电压,13,2,65535\n")
        project = self.api("/api/v1/config/iec104-preview", "POST", body)["project"]
        self.assertEqual(project["ev8000Outputs"]["schemaVersion"], 1)
        draft = self.save(project)
        self.validate(draft["draftRevision"])
        self.service.stop(); self.service.start()
        self.assertEqual(self.api("/api/v1/config")["project"]["ev8000Outputs"], project["ev8000Outputs"])
        for mutate in ("missing", "version", "mapping", "profile", "quality"):
            invalid = copy.deepcopy(project)
            if mutate == "missing": del invalid["ev8000Outputs"]
            elif mutate == "version": invalid["ev8000Outputs"]["schemaVersion"] = 2
            elif mutate == "mapping": invalid["ev8000Outputs"]["channels"][0]["mappings"].pop()
            elif mutate == "profile": invalid["channels"][1]["config"]["payloadProfileId"] = "powercomm.point.v1"
            else: invalid["channels"][1]["qualityLossPolicy"] = 1
            draft = self.save(invalid)
            self.api("/api/v1/config/validate", "POST", {"revision": draft["draftRevision"]}, status=422)
        # Existing generic profiles retain all previously valid UDP address keys.
        legacy = copy.deepcopy(project)
        del legacy["ev8000Outputs"]
        legacy["channels"][1]["config"]["payloadProfileId"] = "powercomm.point.v1"
        for binding in legacy["bindings"]:
            if binding["channelId"] == "output": binding["address"]["key"] = "ev8000:" + binding["address"]["key"]
        draft = self.save(legacy)
        self.validate(draft["draftRevision"])

    def test_runtime_logs_are_separate_and_survive_restart(self):
        self.activate_server()
        records = self.api("/api/v1/logs")["items"]
        self.assertTrue(any(item["resource"] == "server-1" and item["message"] == "running" for item in records))
        self.assertTrue(all("level" in item and "action" not in item for item in records))
        self.service.stop(); self.service.start()
        ids = {item["id"] for item in self.api("/api/v1/logs")["items"]}
        self.assertTrue({item["id"] for item in records}.issubset(ids))
        statistics = self.api("/api/v1/channels")["items"][0]["statistics"]
        self.assertEqual(statistics["queued"], 0)
        self.assertRegex(statistics["receivedPoints"], r"^\d+$")
        diagnostics = self.api("/api/v1/diagnostics")
        self.assertEqual(diagnostics["system"]["mode"], "standalone")
        self.assertNotIn(self.service.token, json.dumps(diagnostics))
        self.assertTrue(diagnostics["logs"]["items"])
        self.api("/api/v1/diagnostics", status=401, authenticated=False)

    def test_log_filter_combinations_time_boundaries_and_numeric_sort(self):
        project, revision = self.activate_server()
        for _ in range(3):
            self.api("/api/v1/channels/server-1/commands", "POST", {"command": "restart"}, status=202)
            self.wait_for(lambda: self.api("/api/v1/channels")["items"][0], lambda item: item["state"] == "running")
        with socket.socket() as occupied:
            occupied.bind(("127.0.0.1", 0)); occupied.listen(1)
            broken = server_project(project, occupied.getsockname()[1])
            draft = self.save(broken)["draftRevision"]
            self.validate(draft); self.apply(draft, revision, succeeded=False)
        rows = self.api("/api/v1/logs?limit=100")["items"]
        self.assertGreater(len(rows), 10)
        self.assertTrue(any(row["level"] == "error" for row in rows))
        ascending = self.api("/api/v1/logs?sort=id&order=asc&limit=100")["items"]
        self.assertEqual([int(row["id"]) for row in ascending], sorted(int(row["id"]) for row in rows))
        expected = sorted((row for row in rows if row["level"] == "info" and row["resource"] == "server-1"
                           and "running" in row["message"].lower()), key=lambda row: (row["time"], int(row["id"])))
        earliest = expected[0]["time"]
        latest = (datetime.fromisoformat(expected[-1]["time"].replace("Z", "+00:00")) + timedelta(milliseconds=1)).isoformat(timespec="milliseconds").replace("+00:00", "Z")
        filters = dict(q="RUNNING", level="info", resource="server-1", sort="time", order="asc", from_=earliest, to=latest)
        filters["from"] = filters.pop("from_")
        page = self.api("/api/v1/logs?" + urlencode({**filters, "offset": 1, "limit": 1}))
        self.assertEqual(page["total"], len(expected))
        self.assertEqual(page["items"], expected[1:2])
        self.assertEqual(self.api("/api/v1/logs?" + urlencode({**filters, "offset": 999}))["items"], [])
        before = self.api("/api/v1/logs?" + urlencode({"to": earliest, "limit": 100}))["items"]
        self.assertTrue(all(row["time"] < earliest for row in before))
        after = self.api("/api/v1/logs?" + urlencode({"from": earliest, "limit": 100}))["items"]
        self.assertTrue(all(row["time"] >= earliest for row in after))
        self.assertTrue(any(row["time"] == earliest for row in after))
        self.assertEqual(self.api("/api/v1/logs?q=SERVER-1")["total"], sum(row["resource"] == "server-1" for row in rows))
        self.assertEqual(self.api("/api/v1/logs?q=%25")["total"], 0)
        self.assertEqual(self.api("/api/v1/logs?resource=missing")["total"], 0)
        self.assertEqual(self.api("/api/v1/logs?level=warning")["total"], 0)
        zero_offset = earliest.replace("Z", "+00:00")
        self.assertEqual(self.api("/api/v1/logs?" + urlencode({"from": zero_offset})),
                         self.api("/api/v1/logs?" + urlencode({"from": earliest})))

    def test_list_queries_reject_unknown_duplicate_unbounded_and_invalid_filters(self):
        common = ("q=" + "x" * 129, "q=%00", "q=a&q=b", "sort=message", "order=DESC", "unknown=x", "limit=1&limit=2")
        specific = {
            "points": ("channelId=", "channelId=" + "x" * 129, "quality=invalid", "quality=GOOD", "sort=time"),
            "logs": ("resource=", "resource=" + "x" * 129, "level=debug", "level=ERROR", "sort=name", "from=", "to=not-a-date",
                     "from=2026-02-30T00:00:00Z", "from=2026-10-02T00:00:00%2B08:00",
                     "from=2026-10-02T00:00:00.0001Z", "from=2026-10-02",
                     "from=2026-10-03T00:00:00Z&to=2026-10-02T00:00:00Z",
                     "from=2026-10-02T00:00:00Z&to=2026-10-02T00:00:00Z"),
        }
        for resource, filters in specific.items():
            self.api(f"/api/v1/{resource}?q=x", status=401, authenticated=False)
            self.api(f"/api/v1/{resource}?q=" + "x" * 128)
            for query in (*common, *filters):
                with self.subTest(resource=resource, query=query):
                    error = self.api(f"/api/v1/{resource}?{query}", status=400)
                    self.assertEqual(error["code"], "INVALID_QUERY")

    def test_origin_host_and_pagination_are_checked(self):
        self.api("/api/v1/system", status=403, headers={"Origin": "http://untrusted.invalid"})
        self.api("/api/v1/system", status=403, headers={"Host": f"untrusted.invalid:{self.service.port}"})
        self.api("/api/v1/system", status=403, headers={"Host": "127.0.0.1"})
        self.api("/api/v1/system", headers={"Origin": f"http://127.0.0.1:{self.service.port}"})
        for query in ("limit=101", "offset=-1", "limit=0", "limit=not-a-number"):
            with self.subTest(query=query):
                self.api(f"/api/v1/channels?{query}", status=400)

    def test_http_parser_rejects_oversized_and_ambiguous_requests(self):
        prefix = f"Host: 127.0.0.1:{self.service.port}\r\nAuthorization: Bearer {self.service.token}\r\n".encode()
        attacks = [
            (b"GET /api/v1/system HTTP/1.1\r\n" + prefix + b"X-Padding: " + b"x" * (17 * 1024), 413),
            (b"PUT /api/v1/config/draft HTTP/1.1\r\n" + prefix + b"Content-Length: 9000000\r\nContent-Type: application/json\r\n\r\n", 413),
            (b"POST /api/v1/config/validate HTTP/1.1\r\n" + prefix + b"Content-Length: 2\r\nContent-Length: 2\r\n\r\n{}", 400),
            (b"POST /api/v1/config/validate HTTP/1.1\r\n" + prefix + b"Transfer-Encoding: chunked\r\n\r\n0\r\n\r\n", 400),
            (b"PUT /api/v1/config/draft HTTP/1.1\r\n" + prefix + b"Content-Length: 1\r\nContent-Type: application/json\r\n\r\n[", 400),
        ]
        for index, (request, expected) in enumerate(attacks):
            with self.subTest(attack=index):
                status, body = self.service.raw(request)
                self.assertEqual(status, expected, body)
                self.assertTrue(json.loads(body)["error"]["traceId"])
        self.api("/api/v1/system")

    def test_static_files_do_not_escape_web_root_or_mask_api_errors(self):
        secret = self.directory / "outside.txt"
        secret.write_text("not-a-web-resource")
        (self.web_root / "escape.txt").symlink_to(secret)
        for path in ("/../outside.txt", "/%2e%2e/outside.txt", "/escape.txt", "/.hidden", "/assets/missing.js"):
            with self.subTest(path=path):
                status, _, body = self.service.request(path, authenticated=False)
                self.assertIn(status, (400, 404), body)
                self.assertNotIn(b"not-a-web-resource", body)
        self.api("/api/v1/does-not-exist", status=404, headers={"Accept": "text/html"})
        status, headers, body = self.service.request("/", authenticated=False)
        self.assertEqual(status, 200)
        self.assertIn(b"<html", body.lower())
        self.assertEqual(headers["Cache-Control"], "no-cache")
        self.assertIn("frame-ancestors 'none'", headers["Content-Security-Policy"])
        status, head_headers, empty = self.service.request("/", "HEAD", authenticated=False)
        self.assertEqual((status, empty), (200, b""))
        self.assertEqual(int(head_headers["Content-Length"]), len(body))
        self.assertEqual(head_headers["Connection"].lower(), "close")
        manifest = json.loads((self.web_root / "web-build.json").read_text())
        for asset in manifest["assets"]:
            with self.subTest(asset=asset["url"]):
                status, headers, body = self.service.request(asset["url"], authenticated=False)
                self.assertEqual(status, 200)
                self.assertEqual(hashlib.sha256(body).hexdigest(), asset["sha256"])
                self.assertEqual(headers["Content-Type"], asset["mimeType"])
        for route in manifest["documentRoutes"]:
            status, _, body = self.service.request(route, authenticated=False, headers={"Accept": "text/html"})
            self.assertEqual(status, 200)
            self.assertIn(b"<html", body.lower())
        for route in ("/unregistered-document", "/ops", "/assets/unregistered", "/web-build.json"):
            self.assertEqual(self.service.request(route, authenticated=False)[0], 404)

    def test_web_host_and_context_preserve_local_identity_boundary(self):
        status, headers, raw = self.service.request("/api/v1/web/host", authenticated=False)
        self.assertEqual(status, 200)
        host = json.loads(raw)
        self.assertEqual(host["schemaVersion"], "1")
        self.assertEqual(host["hostKind"], "forwardLocal")
        self.assertEqual(host["authKind"], "bearerToken")
        self.assertEqual(headers["Cache-Control"], "no-store")
        self.assertNotIn("user", host)
        self.assertNotIn("workspaces", host)
        self.assertEqual(self.service.request("/api/v1/web/context", authenticated=False)[0], 401)
        status, _, raw = self.service.request("/api/v1/web/context")
        self.assertEqual(status, 200)
        context = json.loads(raw)
        self.assertEqual(context["configAuthority"], "localForward")
        self.assertEqual(context["workspaces"], [{"id":"forward", "name":"采集转发", "entryPath":"/"}])
        self.assertNotIn("authzVersion", context)
        self.assertNotIn("history", context["modules"])
        self.assertNotIn(self.service.token, raw.decode())
        self.assertEqual(self.service.request("/api/v1/web/host?hostKind=scada", authenticated=False)[0], 400)
        self.assertEqual(self.service.request("/api/v1/web/context?projectId=other")[0], 400)

    def test_web_manifest_host_or_hash_mismatch_refuses_startup(self):
        self.service.stop()
        path = self.web_root / "web-build.json"
        manifest = json.loads(path.read_text())
        original = copy.deepcopy(manifest)
        for mutation in ("host", "hash"):
            candidate = copy.deepcopy(original)
            if mutation == "host": candidate["hostKind"] = "scada"
            else: candidate["assets"][0]["sha256"] = "0" * 64
            path.write_text(json.dumps(candidate))
            failed = OwnedService(self.directory / mutation, self.web_root)
            failed.directory.mkdir()
            try:
                with self.subTest(mutation=mutation), self.assertRaisesRegex(AssertionError, "exited at startup"):
                    failed.start()
            finally:
                failed.stop()

    def test_draft_conflict_and_validation_preserve_running_authority(self):
        original = self.api("/api/v1/config")
        self.assertEqual(original["project"]["schemaVersion"], 6)
        self.api("/api/v1/config/apply", "POST", {"revision": original["draftRevision"], "expectedActiveRevision": None}, status=409)
        changed = self.save(original["project"])
        error = self.api("/api/v1/config/draft", "PUT", {"expectedRevision": original["draftRevision"], "project": original["project"]}, status=409)
        self.assertEqual(error["code"], "REVISION_CONFLICT")
        self.assertEqual(self.api("/api/v1/config")["draftRevision"], changed["draftRevision"])
        self.assertIsNone(self.api("/api/v1/system")["activeRevision"])
        invalid = self.save({"schemaVersion": 5})
        self.api("/api/v1/config/validate", "POST", {"revision": invalid["draftRevision"]}, status=422)
        self.assertIsNone(self.api("/api/v1/config")["validatedRevision"])

    def test_empty_project_can_be_validated_applied_and_restored(self):
        initial = self.api("/api/v1/config")
        revision = initial["draftRevision"]
        self.validate(revision)
        self.apply(revision)
        system = self.api("/api/v1/system")
        self.assertEqual(system["activeRevision"], revision)
        # Applying an intentionally idle project loads it without claiming that channels run.
        self.assertEqual(system["runtimeState"], "ready")
        self.assertEqual(system["channelCount"], 0)
        self.assertEqual(self.api("/api/v1/health/ready", authenticated=False)["status"], "ready")
        self.assertEqual(self.service.stop(), 0)
        self.service.start()
        system = self.wait_for(lambda: self.api("/api/v1/system"), lambda item: item["runtimeState"] == "ready")
        self.assertEqual(system["activeRevision"], revision)
        self.assertEqual(self.api("/api/v1/health/ready", authenticated=False)["status"], "ready")

    def test_disabled_only_project_is_applied_without_opening_channel(self):
        project = server_project(self.api("/api/v1/config")["project"], available_port())
        project["channels"][0]["enabled"] = False
        revision = self.save(project)["draftRevision"]
        self.validate(revision)
        self.apply(revision)
        system = self.api("/api/v1/system")
        self.assertEqual(system["activeRevision"], revision)
        self.assertEqual(system["runtimeState"], "ready")
        self.assertEqual(system["channelCount"], 1)
        self.assertEqual(self.api("/api/v1/channels")["items"][0]["state"], "stopped")
        self.assertEqual(self.api("/api/v1/health/ready", authenticated=False)["status"], "ready")
        with socket.socket() as probe:
            probe.bind(("127.0.0.1", project["channels"][0]["config"]["port"]))
            probe.listen(1)

    def test_server_channel_commands_report_real_runtime_state(self):
        project, revision = self.activate_server()
        channel = self.api("/api/v1/channels?limit=1")["items"][0]
        self.assertEqual(channel["id"], "server-1")
        self.assertEqual(channel["protocol"], "iec104")
        self.assertEqual(channel["role"], "server")
        self.assertEqual(channel["state"], "running")
        with socket.create_connection(("127.0.0.1", project["channels"][0]["config"]["port"]), timeout=3):
            pass
        for command, expected in (("stop", "stopped"), ("start", "running"), ("restart", "running")):
            with self.subTest(command=command):
                self.api("/api/v1/channels/server-1/commands", "POST", {"command": command}, status=202)
                self.wait_for(lambda: self.api("/api/v1/channels")["items"][0], lambda item: item["state"] == expected)
        self.assertEqual(self.api("/api/v1/system")["activeRevision"], revision)
        self.api("/api/v1/channels/missing/commands", "POST", {"command": "stop"}, status=404)

    def test_failed_apply_keeps_old_revision_and_restores_old_listener(self):
        project, original_revision = self.activate_server()
        with socket.socket() as occupied:
            occupied.bind(("127.0.0.1", 0))
            occupied.listen(1)
            broken = server_project(project, occupied.getsockname()[1], "occupied listener")
            draft = self.save(broken)
            self.validate(draft["draftRevision"])
            self.apply(draft["draftRevision"], original_revision, succeeded=False)
            system = self.wait_for(lambda: self.api("/api/v1/system"), lambda item: item["runtimeState"] == "running")
            self.assertEqual(system["activeRevision"], original_revision)
            self.assertEqual(self.api("/api/v1/config")["activeRevision"], original_revision)
            with socket.create_connection(("127.0.0.1", project["channels"][0]["config"]["port"]), timeout=3):
                pass
        self.assertTrue(self.api("/api/v1/config")["lastError"])

    def test_rollback_and_restart_preserve_versions_and_audit(self):
        project, first_revision = self.activate_server()
        revised = copy.deepcopy(project)
        revised["channels"][0]["name"] = "updated channel name"
        second = self.save(revised)["draftRevision"]
        self.validate(second)
        self.apply(second, first_revision)
        self.assertEqual(self.api("/api/v1/config")["previousRevision"], first_revision)
        self.api("/api/v1/config/rollback", "POST", {"expectedActiveRevision": first_revision}, status=409)
        operation = self.api("/api/v1/config/rollback", "POST", {"expectedActiveRevision": second}, status=202)
        self.wait_operation(operation["operationId"])
        before = self.api("/api/v1/config")
        self.assertEqual(before["activeRevision"], first_revision)
        audits = self.api("/api/v1/audit-events?limit=100")
        before_ids = {item["id"] for item in audits["items"]}
        self.assertIn("config.rollback", {item["action"] for item in audits["items"]})
        self.assertEqual(self.service.stop(), 0)
        self.service.start()
        system = self.wait_for(lambda: self.api("/api/v1/system"), lambda item: item["runtimeState"] == "running")
        self.assertEqual(system["activeRevision"], first_revision)
        restored = self.api("/api/v1/config")
        for key in ("activeRevision", "draftRevision", "previousRevision"):
            self.assertEqual(restored[key], before[key])
        after = self.api("/api/v1/audit-events?limit=100")
        self.assertTrue(before_ids.issubset({item["id"] for item in after["items"]}))
        self.assertGreater(after["total"], audits["total"])
        self.assertEqual(self.api("/api/v1/channels")["items"][0]["name"], project["channels"][0]["name"])

    def test_websocket_ticket_is_single_use_and_reconnect_requests_resync(self):
        self.api("/api/v1/events-ticket", "POST", {}, status=401, authenticated=False)
        ticket = self.api("/api/v1/events-ticket", "POST", {})
        self.assertEqual(ticket["expiresIn"], 30)
        status, stream = self.service.websocket(ticket["ticket"])
        self.assertEqual(status, 101)
        self.addCleanup(stream.close)
        event = stream.event()
        self.assertEqual(event["type"], "resync.required")
        self.assertTrue({"serviceTime", "resourceId", "sequence", "configRevision"}.issubset(event))
        self.assertIsInstance(event["sequence"], str)
        duplicate, _ = self.service.websocket(ticket["ticket"])
        self.assertEqual(duplicate, 401)
        draft = self.api("/api/v1/config")
        self.save(draft["project"])
        self.assertEqual(stream.event()["type"], "config.draft")
        stream.close()
        next_ticket = self.api("/api/v1/events-ticket", "POST", {})
        status, second = self.service.websocket(next_ticket["ticket"])
        self.assertEqual(status, 101)
        self.addCleanup(second.close)
        self.assertEqual(second.event()["type"], "resync.required")
        self.api("/api/v1/config")

    def test_tls_management_uses_verified_https_and_secure_events(self):
        self.assertEqual(self.service.stop(), 0)
        certificate = self.directory / "test.crt"
        key = self.directory / "test.key"
        subprocess.run(["openssl", "req", "-x509", "-newkey", "ec", "-pkeyopt", "ec_paramgen_curve:prime256v1",
                        "-nodes", "-keyout", str(key), "-out", str(certificate), "-days", "1",
                        "-subj", "/CN=localhost", "-addext", "subjectAltName=IP:127.0.0.1"],
                       check=True, capture_output=True, timeout=10)
        invalid = self.directory / "invalid.pem"
        invalid.write_text("not a PEM credential")
        other_key = self.directory / "other.key"
        subprocess.run(["openssl", "genpkey", "-algorithm", "EC", "-pkeyopt", "ec_paramgen_curve:prime256v1",
                        "-out", str(other_key)], check=True, capture_output=True, timeout=10)
        for cert_file, key_file in ((invalid, key), (certificate, invalid), (certificate, other_key)):
            with self.subTest(cert=cert_file.name, key=key_file.name):
                data = self.directory / "rejected-tls"
                result = subprocess.run(
                    [str(EXECUTABLE), "--management-port", "0", "--data-dir", str(data),
                     "--management-cert", str(cert_file), "--management-key", str(key_file)],
                    cwd=ROOT, stdin=subprocess.DEVNULL, capture_output=True, timeout=5)
                self.assertEqual(result.returncode, 2)
                self.assertFalse(data.exists(), "TLS errors must precede local service initialization")
        self.service.start(certificate=certificate, key=key)
        self.api("/api/v1/system", status=401, authenticated=False)
        self.api("/api/v1/system", headers={"Origin": f"https://127.0.0.1:{self.service.port}"})
        self.api("/api/v1/system", status=403, headers={"Origin": f"http://127.0.0.1:{self.service.port}"})
        ticket = self.api("/api/v1/events-ticket", "POST", {})["ticket"]
        status, stream = self.service.websocket(ticket)
        self.assertEqual(status, 101)
        self.addCleanup(stream.close)
        self.assertEqual(stream.connection.version(), "TLSv1.3")
        self.assertEqual(stream.event()["type"], "resync.required")
        self.assertEqual(self.service.websocket(ticket)[0], 401)
        older = ssl.create_default_context(cafile=str(certificate))
        older.maximum_version = ssl.TLSVersion.TLSv1_2
        with socket.create_connection(("127.0.0.1", self.service.port), timeout=5) as plain:
            with self.assertRaises(ssl.SSLError):
                older.wrap_socket(plain, server_hostname="127.0.0.1")
        self.api("/api/v1/system")

    def test_event_capacity_keeps_http_available(self):
        for _ in range(16):
            ticket = self.api("/api/v1/events-ticket", "POST", {})["ticket"]
            status, stream = self.service.websocket(ticket)
            self.assertEqual(status, 101)
            self.addCleanup(stream.close)
            self.assertEqual(stream.event()["type"], "resync.required")
        ticket = self.api("/api/v1/events-ticket", "POST", {})["ticket"]
        self.assertEqual(self.service.websocket(ticket)[0], 401)
        self.api("/api/v1/system")

    def test_event_connection_remains_read_only(self):
        ticket = self.api("/api/v1/events-ticket", "POST", {})["ticket"]
        status, stream = self.service.websocket(ticket)
        self.assertEqual(status, 101)
        self.addCleanup(stream.close)
        self.assertEqual(stream.event()["type"], "resync.required")
        # Empty, masked text frame. Policy violation closes the stream.
        stream.connection.sendall(b"\x81\x80" + os.urandom(4))
        frame, length = stream.read(2)
        self.assertEqual(frame, 0x88)
        self.assertLessEqual(length, 125)
        self.assertEqual(struct.unpack("!H", stream.read(length)[:2])[0], 1008)

    def test_existing_insecure_token_files_are_rejected(self):
        for case in ("short", "group-readable", "symlink"):
            with self.subTest(case=case):
                data = self.directory / f"token-{case}"
                data.mkdir()
                token = data / "management.token"
                if case == "symlink":
                    target = self.directory / "external-token"
                    target.write_text("t" * 64)
                    target.chmod(0o600)
                    token.symlink_to(target)
                else:
                    token.write_text("short" if case == "short" else "t" * 64)
                    token.chmod(0o640 if case == "group-readable" else 0o600)
                result = subprocess.run(
                    [str(EXECUTABLE), "--management-port", "0", "--data-dir", str(data)],
                    cwd=ROOT, stdin=subprocess.DEVNULL, capture_output=True, timeout=5,
                )
                self.assertNotEqual(result.returncode, 0)
        self.api("/api/v1/system")

    def test_second_writer_and_public_plaintext_listener_are_rejected(self):
        for extra in (
            ["--data-dir", str(self.service.data)],
            ["--data-dir", str(self.directory / "public-data"), "--management-address", "0.0.0.0"],
        ):
            with self.subTest(extra=extra):
                result = subprocess.run([str(EXECUTABLE), "--management-port", "0", *extra], cwd=ROOT, stdin=subprocess.DEVNULL, capture_output=True, timeout=5)
                self.assertNotEqual(result.returncode, 0)
        self.api("/api/v1/system")


def main():
    global EXECUTABLE, WEB_ROOT
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--executable", type=Path, default=EXECUTABLE)
    parser.add_argument("--web-root", type=Path, default=WEB_ROOT)
    options, unittest_args = parser.parse_known_args()
    EXECUTABLE = options.executable.resolve()
    WEB_ROOT = options.web_root.resolve()
    unittest.main(argv=[sys.argv[0], *unittest_args], verbosity=2)


if __name__ == "__main__":
    main()
