"""Launch the real Forward-local web profile on loopback; no runtime or devices."""
import argparse
import http.client
import json
import os
from pathlib import Path
import socket
import subprocess
import tempfile
import time


def request(port, method, path, headers=None, document=None):
    client = http.client.HTTPConnection("127.0.0.1", port, timeout=3)
    try:
        body = None if document is None else json.dumps(document).encode("utf-8")
        client.request(method, path, body=body, headers=headers or {})
        res = client.getresponse()
        return res.status, res.getheaders(), json.loads(res.read())
    finally:
        client.close()


def run(binary):
    channel = socket.socket()
    channel.bind(("127.0.0.1", 0))
    port = channel.getsockname()[1]
    channel.close()
    origin = "https://isolated-forward.example"
    base = "/api/forward-local/v1/control-routes"
    with tempfile.TemporaryDirectory(prefix="forward-control-entry-") as directory:
        isolated = Path(directory)
        os.chmod(isolated, 0o700)
        with (isolated / "server.log").open("wb") as log:
            service = subprocess.Popen(
                [str(binary), "--forward-local", "--data-dir", str(isolated),
                 "--listen", "127.0.0.1", "--port", str(port), "--origin", origin],
                stdin=subprocess.DEVNULL, stdout=log, stderr=log,
            )
            try:
                for _ in range(120):
                    if service.poll() is not None:
                        raise AssertionError((isolated / "server.log").read_text(errors="replace"))
                    try:
                        if request(port, "GET", "/api/v1/health")[0] == 200:
                            break
                    except (OSError, ValueError):
                        pass
                    time.sleep(0.05)
                else:
                    raise AssertionError("Forward-local loopback health endpoint did not respond")
                assert request(port, "GET", base)[0] == 401
                target_url = "/api/forward-local/v1/control-targets"
                assert request(port, "GET", target_url)[0] == 401
                headers = {"Origin": origin, "Content-Type": "application/json"}
                status, response_headers, login = request(port, "POST", "/api/v1/auth/login", headers,
                    {"schemaVersion": "1", "username": "admin", "password": "admin123"})
                assert status == 200, login
                cookie = next(v for k, v in response_headers if k.lower() == "set-cookie").split(";")[0]
                headers["Cookie"] = cookie
                status, _, point_catalog = request(port, "GET", target_url, headers)
                assert status == 200 and point_catalog["available"] is False and point_catalog["targets"] == [], point_catalog
                status, _, state = request(port, "GET", base, headers)
                assert status == 200, state
                assert state["available"] is state["active"] is False, state
                assert state["project"] == "local-project", state
                assert not any(state["permissions"].values()), state
                draft = {"schemaVersion": 1, "expectedGeneration": "0", "draftSha256": "", "routes": []}
                assert request(port, "POST", base + "/draft", headers, draft)[0] == 403
                headers["X-Csrf-Token"] = login["csrfToken"]
                assert request(port, "POST", base + "/draft", headers, draft)[0] == 409
                assert request(port, "GET", "/api/forward-local/v1/control-journal/backup", headers)[0] == 409
                assert not (isolated / "control-routes.sqlite").exists()
                assert not (isolated / "control-journal.sqlite").exists()
                assert not (isolated / "runtime.sock").exists()
            finally:
                service.terminate()
                try:
                    service.wait(timeout=6)
                except subprocess.TimeoutExpired:
                    service.kill()
                    service.wait(timeout=3)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--binary", required=True, type=Path)
    run(parser.parse_args().binary.resolve())
