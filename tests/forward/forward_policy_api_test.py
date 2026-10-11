#!/usr/bin/env python3
"""Real IEC104 and isolated process checks for rule policy and ordinary replay."""
import argparse
import copy
import json
from pathlib import Path
import queue
import socket
import struct
import threading
import time
import unittest

import management_api_test as common


class Source:
    def __init__(self):
        self.listener = socket.socket()
        self.listener.bind(('127.0.0.1', 0)); self.listener.listen(4); self.listener.settimeout(.1)
        self.port = self.listener.getsockname()[1]
        self.commands = queue.Queue(); self.stopped = threading.Event(); self.ready = threading.Event()
        self.failures = []
        self.thread = threading.Thread(target=self.run, daemon=True); self.thread.start()

    def run(self):
        while not self.stopped.is_set():
            try:
                conn, _ = self.listener.accept()
            except socket.timeout:
                continue
            except OSError:
                return
            with conn:
                conn.settimeout(.03); buffer = b''; sequence = 0; active = False
                self.ready.clear()
                try:
                    while not self.stopped.is_set():
                        try:
                            chunk = conn.recv(4096)
                            if not chunk:
                                break
                            buffer += chunk
                        except socket.timeout:
                            pass
                        while len(buffer) >= 2 and len(buffer) >= buffer[1] + 2:
                            frame, buffer = buffer[:buffer[1] + 2], buffer[buffer[1] + 2:]
                            if frame[2:6] == b'\x07\0\0\0':
                                conn.sendall(b'\x68\x04\x0b\0\0\0'); active = True; self.ready.set()
                            elif frame[2:6] == b'\x43\0\0\0':
                                conn.sendall(b'\x68\x04\x83\0\0\0')
                        if active:
                            try:
                                values = self.commands.get_nowait()
                            except queue.Empty:
                                continue
                            for value, quality in values:
                                asdu = bytes((13, 1, 3, 0, 1, 0, 1, 0, 0)) + struct.pack('<fB', value, quality)
                                conn.sendall(bytes((0x68, len(asdu) + 4)) + struct.pack('<HH', sequence * 2, 0) + asdu)
                                sequence += 1
                except (BrokenPipeError, ConnectionResetError):
                    pass
                except Exception as error:
                    if not self.stopped.is_set():
                        self.failures.append(str(error))

    def send(self, values):
        if not self.ready.wait(5):
            raise AssertionError('IEC104 source did not enter STARTDT')
        self.commands.put(values)

    def close(self):
        self.stopped.set(); self.listener.close(); self.thread.join(2)


class Target:
    def __init__(self, port):
        self.socket = socket.create_connection(('127.0.0.1', port), timeout=3)
        self.socket.settimeout(.2); self.socket.sendall(b'\x68\x04\x07\0\0\0'); self.buffer = b''

    def values(self, count, timeout=8):
        values = []; deadline = time.monotonic() + timeout
        while len(values) < count and time.monotonic() < deadline:
            try:
                chunk = self.socket.recv(4096)
            except socket.timeout:
                continue
            if not chunk:
                break
            self.buffer += chunk
            while len(self.buffer) >= 2 and len(self.buffer) >= self.buffer[1] + 2:
                frame, self.buffer = self.buffer[:self.buffer[1] + 2], self.buffer[self.buffer[1] + 2:]
                if frame[2] & 1 == 0:
                    self.socket.sendall(b'\x68\x04\x01\0' + struct.pack('<H', struct.unpack('<H', frame[2:4])[0] + 2))
                    asdu = frame[6:]
                    if len(asdu) >= 14 and asdu[0] == 13 and asdu[6:9] == b'\xe9\x03\0':
                        value, quality = struct.unpack('<fB', asdu[9:14]); values.append((value, quality))
                elif frame[2:6] == b'\x43\0\0\0':
                    self.socket.sendall(b'\x68\x04\x83\0\0\0')
        return values

    def close(self):
        self.socket.close()


class Tests(unittest.TestCase):
    setUp = common.ManagementApiTests.setUp
    api = common.ManagementApiTests.api
    wait_for = common.ManagementApiTests.wait_for
    save = common.ManagementApiTests.save
    validate = common.ManagementApiTests.validate
    apply = common.ManagementApiTests.apply
    wait_operation = common.ManagementApiTests.wait_operation

    def configure(self, policy, filter=None):
        source = Source(); self.addCleanup(source.close)
        port = common.available_port()
        preview = self.api('/api/v1/config/iec104-preview', 'POST',
            dict(remoteAddress='127.0.0.1', remotePort=source.port, remoteCommonAddress=1,
                 listenAddress='127.0.0.1', listenPort=port, localCommonAddress=1,
                 pointsCsv='id,name,type,inputIoa,outputIoa\np,Measurement,13,1,1001\n'))
        project = preview['project']; project['channels'][0]['config']['automaticGeneralInterrogation'] = False
        project['forwardRules'][0]['sendPolicy'] = policy
        if filter is not None:
            project['forwardRules'][0]['filter'] = filter
        revision = self.save(project)['draftRevision']; self.validate(revision); self.apply(revision)
        self.assertTrue(source.ready.wait(5))
        return source, port, project, revision

    def test_sigkill_committed_fifo_replays_after_target_active(self):
        source, port, _, revision = self.configure(dict(mode='everyUpdate', durable=True))
        source.send([(10, 0), (20, 0), (30, 0)])
        before = self.wait_for(lambda: self.api('/api/v1/forward-queue'), lambda p: p['activeCount'] == '3')
        self.assertEqual(before['inFlight'], 0); self.assertIsNone(before['lastCompletion'])
        self.service.process.kill(); self.service.process.wait(timeout=5); self.service.stop(); self.service.start()
        recovered = self.wait_for(lambda: self.api('/api/v1/forward-queue'), lambda p: p['activeCount'] == '3')
        self.assertEqual(recovered['activeScope'], before['activeScope'])
        self.assertEqual(self.api('/api/v1/config/status')['activeRevision'], revision)
        target = Target(port); self.addCleanup(target.close)
        self.assertEqual(target.values(3), [(10.0, 0), (20.0, 0), (30.0, 0)])
        drained = self.wait_for(lambda: self.api('/api/v1/forward-queue'), lambda p: p['activeCount'] == '0')
        self.assertEqual(drained['lastCompletion']['evidence'], 'localModelUpdated')
        self.assertFalse(source.failures, source.failures)

    def test_filter_and_deadband_commit_only_eligible_values(self):
        source, _, _, _ = self.configure(dict(mode='onChange', durable=True, deadband=5),
            dict(pointIds=['p'], qualities=['good'], minimum=0, maximum=100))
        source.send([(10, 0), (12, 0), (15, 0), (20, 0x80), (22, 0), (22, 0), (-1, 0), (101, 0)])
        self.wait_for(lambda: self.api('/api/v1/points'), lambda p: p['items'][0]['current'] and p['items'][0]['current']['value'] == 101)
        status = self.api('/api/v1/forward-queue'); self.assertEqual(status['activeCount'], '3')
        # Rejected invalid/out-of-range updates remain real current values but do not enter the target queue.
        self.assertIsNone(status['lastCompletion']); self.assertFalse(source.failures, source.failures)

    def test_periodic_without_observation_and_invalid_policy(self):
        source, _, _, revision = self.configure(dict(mode='periodic', durable=True, intervalMs=100))
        time.sleep(.35); self.assertEqual(self.api('/api/v1/forward-queue')['count'], '0')
        source.send([(44, 0)])
        self.wait_for(lambda: self.api('/api/v1/forward-queue'), lambda p: int(p['activeCount']) >= 2)
        # The saved draft remains separate; invalid policies cannot apply over the running revision.
        current = self.api('/api/v1/config'); project = current['project']; project['forwardRules'][0]['sendPolicy']['mode'] = 'unknown'
        draft = self.save(project)['draftRevision']
        self.api('/api/v1/config/validate', 'POST', {'revision': draft}, status=422)
        self.assertEqual(self.api('/api/v1/config/status')['activeRevision'], revision)
        self.api('/api/v1/forward-queue', status=401, authenticated=False)
        self.api('/api/v1/forward-queue?limit=1', status=400)
        self.api('/api/v1/forward-queue', 'DELETE', status=404)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(); parser.add_argument('--executable', type=Path, required=True)
    args = parser.parse_args(); common.EXECUTABLE = args.executable.resolve()
    unittest.main(argv=[__file__], verbosity=2)
