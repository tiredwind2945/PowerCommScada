#!/usr/bin/env python3
"""Packet-level proxy checks; real SQL faults are verified separately."""

# Explicit test support paths; no production import depends on these modules.
import sys
from pathlib import Path
_test_root = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(_test_root / "tests/support"))
sys.path.insert(0, str(_test_root / "tests/acceptance"))
import json
from pathlib import Path
import socket
import tempfile
import threading
import time
import unittest
from mysql_commit_proxy import ScopeCommitProxy, _packet


def frame(payload):
    return len(payload).to_bytes(3, "little") + b"\0" + payload


class ProxyTest(unittest.TestCase):
    def test_before_commit(self):
        self.exercise("before_commit", 1, False)

    def test_after_commit(self):
        self.exercise("after_commit", 2, True)

    def test_before_commit_with_mysql8_query_attributes(self):
        self.exercise("before_commit", 1, False, True)

    def test_after_commit_with_mysql8_query_attributes(self):
        self.exercise("after_commit", 2, True, True)

    def test_rollback_cannot_select_an_unrelated_later_commit(self):
        self.exercise("before_commit", 2, False, True, True)

    def test_observation_input_commit_selection(self):
        self.exercise("before_commit", 1, False, selection="observations")
        self.exercise("after_commit", 2, True, selection="observations")

    def test_observation_install_commit_selection(self):
        self.exercise("before_commit", 1, False, selection="observation_installations")
        self.exercise("after_commit", 2, True, selection="observation_installations")

    def exercise(self, mode, expected_commits, acknowledged, attributes=False, rollback=False, selection="scope"):
        with tempfile.TemporaryDirectory(prefix="mysql-commit-proxy-") as temp:
            listener = socket.socket()
            listener.bind(("127.0.0.1", 0))
            listener.listen()
            commits = []
            def serve():
                connection, _ = listener.accept()
                with connection:
                    try:
                        while True:
                            data = _packet(connection)
                            if data[4:].lower() in (b"\x03commit", b"\x03\x00\x01commit"):
                                commits.append(True)
                            connection.sendall(frame(b"\0\0\0\x02\0\0\0"))
                    except (EOFError, OSError):
                        pass
            server = threading.Thread(target=serve, daemon=True)
            server.start()
            evidence = Path(temp) / "fault.json"
            proxy = ScopeCommitProxy(listener.getsockname()[1], mode, evidence, selection=selection)
            try:
                with socket.create_connection(("127.0.0.1", proxy.port), timeout=3) as client:
                    if attributes:
                        client.sendall(frame((1 << 27).to_bytes(4, "little") + bytes(29)))
                        self.assertEqual(_packet(client)[4], 0)
                    sql = b"UPDATE project_scope_security_heads SET revision_id=?,graph_version=?,pending_publication_id=NULL WHERE project_id=?"
                    if selection == "observations":
                        sql = b"UPDATE recovery_observation_streams SET next_sequence=?,row_version=? WHERE stream_id=?"
                    elif selection == "observation_installations":
                        sql = b"INSERT INTO recovery_observation_installations(installation_id,operation_id) VALUES(?,?)"
                    marker = frame(b"\x16" + sql)
                    for index in range(2):
                        client.sendall(marker)
                        self.assertEqual(_packet(client)[4], 0)
                        prefix = b"\x03" + (b"\x00\x01" if attributes else b"")
                        if index and rollback:
                            client.sendall(frame(prefix + b"ROLLBACK"))
                            self.assertEqual(_packet(client)[4], 0)
                            client.sendall(frame(prefix + b"COMMIT"))
                            self.assertEqual(_packet(client)[4], 0)
                            break
                        client.sendall(frame(prefix + b"COMMIT"))
                        if not index:
                            self.assertEqual(_packet(client)[4], 0)
                        else:
                            with self.assertRaises((EOFError, ConnectionResetError)):
                                _packet(client)
                server.join(timeout=3)
                if rollback:
                    self.assertEqual(len(commits), expected_commits)
                    self.assertFalse(evidence.exists(), "rolled-back scope transaction must not select an unrelated COMMIT")
                    return
                deadline = time.monotonic() + 3
                while not evidence.exists() and time.monotonic() < deadline:
                    time.sleep(.01)
                report = json.loads(evidence.read_text())
                self.assertEqual(len(commits), expected_commits)
                self.assertEqual(report["serverCommitAcknowledged"], acknowledged)
                self.assertFalse(report["acknowledgementDelivered"])
                self.assertTrue(report["faultFired"])
                self.assertNotIn("revision_id", evidence.read_text())
            finally:
                proxy.close()
                listener.close()


if __name__ == "__main__":
    unittest.main()
