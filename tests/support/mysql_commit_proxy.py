"""Bounded, test-only MySQL classic-protocol COMMIT fault proxy.

Only disposable loopback MySQL with TLS explicitly disabled is supported. No
SQL, credentials, parameter bytes or result rows are logged. It forwards every
packet unchanged except one selected transaction COMMIT. Each connection has
two bounded readers; at most 64 connections and 16 MiB per packet are allowed.
"""
from __future__ import annotations

import json
from pathlib import Path
import socket
import threading
import time


def _acknowledge(stream):
    # libmysql can write a classic packet header and body separately.
    # Immediate ACK avoids a relay-induced 40ms Nagle/delayed-ACK cycle.
    if hasattr(socket, "TCP_QUICKACK"):
        stream.setsockopt(socket.IPPROTO_TCP, socket.TCP_QUICKACK, 1)


def _packet(stream):
    def read(size):
        result = bytearray()
        while len(result) < size:
            block = stream.recv(size - len(result))
            _acknowledge(stream)
            if not block:
                raise EOFError
            result.extend(block)
        return bytes(result)
    header = read(4)
    size = int.from_bytes(header[:3], "little")
    if size > 16 * 1024 * 1024:
        raise ValueError("Test proxy packet budget exceeded")
    return header + read(size)


class ScopeCommitProxy:
    def __init__(self, target_port: int, mode: str, evidence: Path, installation=2, selection="scope"):
        if mode not in ("before_commit", "after_commit") or installation < 1 or selection not in ("scope", "observations", "observation_installations", "retention_chunks", "producer_inputs", "automatic_history"):
            raise ValueError("Invalid test COMMIT fault")
        self.target_port, self.mode = target_port, mode
        self.evidence, self.installation = Path(evidence), installation
        self.selection = selection
        self.lock = threading.Lock()
        self.sockets = set()
        self.connections = 0
        self.installations = 0
        self.fired = False
        self.commands = {}
        self.commit_commands = 0
        self.scope_head_statements = 0
        self.stopping = threading.Event()
        self.listener = socket.socket()
        self.listener.bind(("127.0.0.1", 0))
        self.port = self.listener.getsockname()[1]
        self.listener.listen(64)
        self.listener.settimeout(.2)
        self.acceptor = threading.Thread(target=self._accept, daemon=True)
        self.acceptor.start()

    def _record(self, **event):
        self.evidence.parent.mkdir(parents=True, exist_ok=True)
        event.update(schemaVersion=1, mode=self.mode, selection=self.selection,
                     targetInstallation=self.installation,
                     databaseCommitUnknownInjected=True,
                     observedAtMonotonic=time.monotonic())
        temporary = self.evidence.with_suffix(".pending")
        temporary.write_text(json.dumps(event, indent=2) + "\n")
        temporary.replace(self.evidence)

    @staticmethod
    def _close(stream):
        try:
            stream.shutdown(socket.SHUT_RDWR)
        except OSError:
            pass
        stream.close()

    def _accept(self):
        while not self.stopping.is_set():
            try:
                incoming, _ = self.listener.accept()
            except socket.timeout:
                continue
            except OSError:
                break
            incoming.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
            with self.lock:
                if self.connections >= 64:
                    incoming.close()
                    continue
                self.connections += 1
            threading.Thread(target=self._connection, args=(incoming,), daemon=True).start()

    def _connection(self, incoming):
        outgoing = None
        state = {"selected": False, "commit": False, "queryAttributes": False,
                 "producerMarked": False}
        try:
            outgoing = socket.create_connection(("127.0.0.1", self.target_port), timeout=5)
            outgoing.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
            outgoing.settimeout(None)
            with self.lock:
                self.sockets.update((incoming, outgoing))

            def server_packets():
                try:
                    while not self.stopping.is_set():
                        # Preserve the server's packet batching. Relaying each
                        # column/EOF as a separate tiny TCP write would add
                        # artificial delayed-ACK latency to every SQL query.
                        packet = outgoing.recv(65536)
                        _acknowledge(outgoing)
                        if not packet:
                            break
                        if state["commit"]:
                            # The server's OK is received but never delivered
                            # to the QMYSQL caller. An ERR cannot count as commit.
                            while len(packet)<5:
                                more=outgoing.recv(65536)
                                _acknowledge(outgoing)
                                if not more:raise EOFError
                                packet+=more
                            okay = packet[4] == 0
                            self._record(faultFired=True, commitForwarded=True,
                                         serverCommitAcknowledged=okay,
                                         acknowledgementDelivered=False)
                            break
                        incoming.sendall(packet)
                except (OSError, EOFError, ValueError):
                    pass
                finally:
                    self._close(incoming)
                    self._close(outgoing)

            reader = threading.Thread(target=server_packets, daemon=True)
            reader.start()
            first = True
            buffered = bytearray()
            while not self.stopping.is_set():
                block = incoming.recv(65536)
                _acknowledge(incoming)
                if not block:
                    break
                held = state["selected"]
                buffered.extend(block)
                packets = []
                while len(buffered) >= 4:
                    size = int.from_bytes(buffered[:3], "little")
                    if size > 16 * 1024 * 1024:
                        raise ValueError("Test proxy packet budget exceeded")
                    if len(buffered) < size + 4:
                        break
                    packets.append(bytes(buffered[:size + 4]))
                    del buffered[:size + 4]
                drop = False
                for packet in packets:
                    payload = packet[4:]
                    if first:
                        first = False
                        if len(payload) >= 32:
                            state["queryAttributes"] = bool(int.from_bytes(payload[:4], "little") & (1 << 27))
                        if len(payload) == 32 and int.from_bytes(payload[:4], "little") & 0x800:
                            self._record(faultFired=False, unsupportedTls=True)
                            drop = True
                            break
                    with self.lock:
                        tag = payload[0] if payload else -1
                        self.commands[tag] = self.commands.get(tag, 0) + 1
                    if payload[:1] in (b"\x03", b"\x16"):
                        sql = payload[1:]
                        if payload[:1] == b"\x03" and state["queryAttributes"]:
                            # MySQL 8 CLIENT_QUERY_ATTRIBUTES prepends the
                            # parameter count and parameter-set count. This
                            # fixture sends no named query attributes.
                            if not sql.startswith(b"\x00\x01"):
                                raise ValueError("Unsupported test query attributes")
                            sql = sql[2:]
                        statement = b" ".join(sql.lower().strip(b"\0 ").split())
                        compact = statement.replace(b" ", b"").replace(b"`", b"")
                        with self.lock:
                            if statement.rstrip(b";\0 ") in (b"commit", b"commit work"): self.commit_commands += 1
                            if b"project_scope_security_heads" in statement: self.scope_head_statements += 1
                        selected_statement = ((self.selection == "scope"
                            and compact.startswith(b"updateproject_scope_security_headssetrevision_id=")
                            and b"pending_publication_id=null" in compact)
                            or (self.selection == "observations"
                                and compact.startswith(b"updaterecovery_observation_streamssetnext_sequence="))
                            or (self.selection == "observation_installations"
                                and compact.startswith(b"insertintorecovery_observation_installations("))
                            or (self.selection == "retention_chunks"
                                and compact.startswith(b"deletefromevent_inputswhereproject_id="))
                            or (self.selection == "automatic_history"
                                and compact.startswith(b"updatehistory_automatic_cleanupsetcursor_point_id="))
                            or (self.selection == "producer_inputs"
                                and compact.startswith((
                                    b"insertintohistory_retention_producer_inputs(",
                                    b"updatehistory_retention_producer_inputssetrow_version=row_version+1,input_state=caseinput_id",
                                ))))
                        # A producer batch writes up to 32 inbox/receipt rows
                        # in one transaction. Count the transaction only once;
                        # a later row must not disarm its selected COMMIT.
                        if selected_statement and not (self.selection == "producer_inputs" and state["producerMarked"]):
                            with self.lock:
                                self.installations += 1
                                state["selected"] = self.installations == self.installation
                            if self.selection == "producer_inputs":
                                state["producerMarked"] = True
                        if statement.rstrip(b";\0 ") in (b"rollback", b"rollback work"):
                            state["selected"] = False
                            state["producerMarked"] = False
                        if state["selected"] and statement.rstrip(b";\0 ") in (b"commit", b"commit work"):
                            with self.lock:
                                trigger = not self.fired
                                if trigger: self.fired = True
                            if trigger:
                                if self.mode == "before_commit":
                                    self._record(faultFired=True, commitForwarded=False,
                                                 serverCommitAcknowledged=False,
                                                 acknowledgementDelivered=False)
                                    drop = True
                                    break
                                state["commit"] = True
                        if self.selection == "producer_inputs" and statement.rstrip(b";\0 ") in (b"commit", b"commit work"):
                            state["selected"] = False
                            state["producerMarked"] = False
                    if held:
                        outgoing.sendall(packet)
                if drop:
                    break
                if not held:
                    # Forward partial header/body writes immediately. Buffering
                    # every client packet until complete creates an artificial
                    # Nagle/delayed-ACK dependency in native prepared statements.
                    # QMYSQL never pipelines COMMIT with its preceding command.
                    outgoing.sendall(block)
        except (OSError, EOFError, ValueError):
            pass
        finally:
            self._close(incoming)
            if outgoing:
                self._close(outgoing)
            with self.lock:
                self.connections -= 1
                self.sockets.discard(incoming)
                self.sockets.discard(outgoing)

    def close(self):
        self.stopping.set()
        self.listener.close()
        with self.lock:
            streams = list(self.sockets)
        for stream in streams:
            self._close(stream)
        self.acceptor.join(timeout=2)
        diagnostic = {"schemaVersion":1, "selection":self.selection, "payloadLogged":False, "commandCounts":self.commands,
                      "commitCommands":self.commit_commands, "scopeHeadStatements":self.scope_head_statements,
                      "installationMarkers":self.installations, "faultFired":self.fired}
        self.evidence.with_suffix(".diagnostics.json").write_text(json.dumps(diagnostic, indent=2)+"\n")
