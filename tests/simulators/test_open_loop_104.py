#!/usr/bin/env python3
"""Loopback-only source accounting tests; never constitute capacity acceptance."""
import argparse
import asyncio
import json
import pathlib
import socket
import subprocess
import tempfile
import unittest
from verify_104_journals import audit

parser = argparse.ArgumentParser()
parser.add_argument('--source', type=pathlib.Path, required=True)
parser.add_argument('--receiver', type=pathlib.Path, required=True)
args, remaining = parser.parse_known_args()


def free_port():
    with socket.socket() as sock:
        sock.bind(('127.0.0.1', 0))
        return sock.getsockname()[1]


class OpenLoopTest(unittest.TestCase):
    def test_receive_journal_and_single_gi_attempt(self):
        with tempfile.TemporaryDirectory(prefix='104-journal-loop-') as tmp:
            directory = pathlib.Path(tmp)
            port = free_port()
            source = subprocess.Popen([str(args.source), '--channels', '1', '--points', '10',
                '--port-base', str(port), '--period-ms', '1000', '--duration-ms', '2000',
                '--output', str(directory / 'source.json'), '--journal', str(directory / 'source.jsonl')],
                stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            receiver = subprocess.Popen([str(args.receiver), '--port', str(port),
                '--state-dir', str(directory / 'receiver'), '--journal', str(directory / 'receiver.jsonl'),
                '--gi-rounds', '1', '--expected-points', '11', '--run-for', '5'],
                stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            try:
                self.assertEqual(source.wait(timeout=15), 0)
                self.assertEqual(receiver.wait(timeout=10), 0)
                state = json.loads((directory / 'receiver/status.json').read_text())
                attempts = state['giMeasurement']['attempts']
                self.assertEqual(len(attempts), 1)
                self.assertFalse(attempts[0]['passed'])  # Do not hide an incomplete GI by retrying.
                result = audit(directory / 'source.jsonl', [directory / 'receiver.jsonl'],
                               1, 10, directory / 'audit.json')
                self.assertTrue(result['passed'], result)
                self.assertEqual(result['sourceEvents'], 20)
            finally:
                for process in (source, receiver):
                    if process.poll() is None:
                        process.kill()
                        process.wait(timeout=5)

    def run_source(self, points, maximum, with_receiver=True, extra=()):
        with tempfile.TemporaryDirectory(prefix='open-loop-104-') as tmp:
            directory = pathlib.Path(tmp)
            port = free_port()
            report = directory / 'source.json'
            source = subprocess.Popen([
                str(args.source), '--channels', '1', '--points', str(points),
                '--port-base', str(port), '--period-ms', '1000', '--duration-ms', '2000',
                '--max-channel-inflight', str(maximum), '--startup-timeout-ms',
                '10000' if with_receiver else '1000', '--output', str(report), *extra],
                stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
            receiver = None
            if with_receiver:
                receiver = subprocess.Popen([str(args.receiver), '--port', str(port),
                    '--state-dir', str(directory / 'receiver'), '--run-for', '15'],
                    stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
            try:
                out, err = source.communicate(timeout=20)
                self.assertTrue(report.exists(), (out, err))
                data = json.loads(report.read_text())
                self.assertTrue(data['complete'])
                self.assertFalse(data['systemAcceptance'])
                self.assertIsNone(data['forwardAccepted'])
                self.assertIsNone(data['centerApplied'])
                self.assertIsNone(data['browserLatencyVerified'])
                return source.returncode, data
            finally:
                if source.poll() is None:
                    source.kill()
                    source.communicate()
                if receiver:
                    receiver.terminate()
                    receiver.communicate(timeout=10)

    def test_fixed_schedule_and_local_acceptance(self):
        code, data = self.run_source(10, 256)
        self.assertEqual(code, 0, data)
        self.assertEqual((data['planned'], data['offered'], data['submitted'], data['protocolAccepted']),
                         ('20', '20', '20', '20'))
        self.assertEqual((data['missed'], data['protocolRejected'], data['pending']), ('0', '0', '0'))

    def test_bounded_window_does_not_defer_missed_slots(self):
        code, data = self.run_source(500, 1)
        self.assertEqual(code, 1, data)
        self.assertEqual(data['planned'], '1000')
        self.assertEqual(data['offered'], data['planned'])
        self.assertGreater(int(data['missed']), 0)
        self.assertEqual(int(data['offered']), int(data['missed']) + int(data['submitted']) + int(data['submissionRejected']))
        self.assertEqual(int(data['submitted']), int(data['protocolAccepted']) + int(data['protocolRejected']) + int(data['pending']))
        self.assertEqual(data['pending'], '0')

    def test_missing_client_cannot_count_as_load(self):
        code, data = self.run_source(10, 256, with_receiver=False)
        self.assertEqual(code, 1, data)
        self.assertEqual(data['offered'], '0')
        self.assertIn('Startup timed out', data['failure'])

    def test_warmup_steady_and_burst_are_separate(self):
        code, data = self.run_source(10, 256, extra=('--warmup-ms', '1000',
            '--burst-duration-ms', '1000', '--burst-period-ms', '1000'))
        self.assertEqual(code, 0, data)
        self.assertEqual([s['name'] for s in data['stages']], ['warmup', 'steady', 'burst'])
        self.assertEqual([s['planned'] for s in data['stages']], ['10', '20', '10'])
        self.assertEqual([s['protocolAccepted'] for s in data['stages']], ['10', '20', '10'])
        self.assertGreaterEqual(int(data['steadyElapsedMs']), 2000)

    def test_eighty_listeners_short_smoke(self):
        # One minimal test master per listener; this is deliberately not a Forward
        # or a system capacity test. Acknowledge I frames to avoid filling the wire window.
        for base in range(32000, 50000, 100):
            held = []
            try:
                for port in range(base, base + 80):
                    sock = socket.socket()
                    sock.bind(('127.0.0.1', port))
                    held.append(sock)
            except OSError:
                pass
            else:
                break
            finally:
                for sock in held:
                    sock.close()
        else:
            self.fail('No free contiguous 80-port range')
        with tempfile.TemporaryDirectory(prefix='open-loop-80-') as tmp:
            report = pathlib.Path(tmp) / 'source.json'
            source = subprocess.Popen([str(args.source), '--channels', '80', '--points', '160',
                '--port-base', str(base), '--period-ms', '1000', '--duration-ms', '2000',
                '--startup-timeout-ms', '30000', '--output', str(report)],
                stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)

            async def client(port):
                for _ in range(200):
                    try:
                        reader, writer = await asyncio.open_connection('127.0.0.1', port)
                        break
                    except OSError:
                        await asyncio.sleep(.05)
                else:
                    raise RuntimeError(f'Listener {port} did not start')
                writer.write(b'\x68\x04\x07\x00\x00\x00')
                await writer.drain()
                try:
                    while True:
                        header = await reader.readexactly(2)
                        frame = await reader.readexactly(header[1])
                        if not frame[0] & 1:
                            receive = (int.from_bytes(frame[:2], 'little') >> 1) + 1
                            writer.write(b'\x68\x04\x01\x00' + (receive << 1).to_bytes(2, 'little'))
                            await writer.drain()
                except (asyncio.IncompleteReadError, ConnectionResetError):
                    pass
                finally:
                    writer.close()
                    await writer.wait_closed()

            async def run_clients():
                tasks = [asyncio.create_task(client(base + i)) for i in range(80)]
                for _ in range(400):
                    if source.poll() is not None:
                        break
                    await asyncio.sleep(.05)
                else:
                    raise RuntimeError('Source did not finish')
                await asyncio.gather(*tasks)
            try:
                asyncio.run(run_clients())
                out, err = source.communicate(timeout=5)
                self.assertEqual(source.returncode, 0, (out, err))
                data = json.loads(report.read_text())
                self.assertEqual((data['planned'], data['protocolAccepted'], data['missed']), ('320', '320', '0'))
                self.assertEqual(len(data['channels']), 80)
                self.assertFalse(data['systemAcceptance'])
            finally:
                if source.poll() is None:
                    source.kill()
                    source.communicate()


if __name__ == '__main__':
    unittest.main(argv=[__file__, *remaining])
