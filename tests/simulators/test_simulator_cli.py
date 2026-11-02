#!/usr/bin/env python3
"""Real-process regression for the Linux development simulator controller."""
import argparse
import json
from pathlib import Path
import socket
import subprocess
import sys
import tempfile
import time
import unittest
import jsonschema

REPO = Path(__file__).resolve().parents[2]
CONTROLLER = REPO / 'tests/support/device_simulator.py'


class ControllerTests(unittest.TestCase):
    def setUp(self):
        self.directory = tempfile.TemporaryDirectory(prefix='powercomm-simulator-cli-')
        self.root = Path(self.directory.name)
        self.base = [sys.executable, str(CONTROLLER), '--executable', str(EXECUTABLE), '--state-dir', str(self.root)]

    def tearDown(self):
        subprocess.run(self.base + ['stop'], capture_output=True, text=True, timeout=20)
        self.directory.cleanup()

    def run_cli(self, *arguments, success=True):
        result = subprocess.run(self.base + list(arguments), capture_output=True, text=True, timeout=40)
        self.assertEqual(result.returncode == 0, success, result.stdout + result.stderr)
        return result.stdout

    def status(self):
        return json.loads(self.run_cli('status'))

    def randomize_ports(self):
        path = self.root / 'config.json'
        config = json.loads(path.read_text())
        sockets = []
        try:
            for device in config['devices']:
                reserved = socket.socket(); reserved.bind(('127.0.0.1', 0)); sockets.append(reserved)
                device['port'] = reserved.getsockname()[1]
        finally:
            for reserved in sockets:
                reserved.close()
        path.write_text(json.dumps(config))

    def wait_status(self, predicate):
        deadline = time.monotonic() + 10
        while time.monotonic() < deadline:
            status = self.status()
            if predicate(status):
                return status
            time.sleep(.1)
        self.fail('Timed out waiting for simulator status')

    def test_controller_lifecycle(self):
        self.run_cli('init')
        self.assertTrue((self.root / 'points.csv').exists())
        project = json.loads((self.root / 'forward-project.json').read_text())
        self.assertEqual(len(project['points']), 14)
        self.randomize_ports()
        self.run_cli('start')
        first = self.status()
        for name, value in [('device-simulator', json.loads((self.root / 'config.json').read_text())),
                            ('scenario', json.loads((self.root / 'scenario.json').read_text())),
                            ('status', json.loads((self.root / 'status.json').read_text()))]:
            schema = json.loads((REPO / f'contracts/simulation/v1/{name}.schema.json').read_text())
            jsonschema.Draft202012Validator.check_schema(schema)
            jsonschema.validate(value, schema)
        self.assertTrue(first['ready']); self.assertTrue(first['running'])
        self.assertEqual(len(first['devices']), 2)
        self.run_cli('start')  # Idempotent, retains the actual process.
        self.assertEqual(self.status()['pid'], first['pid'])
        self.run_cli('set', '104.smoke', '1', success=False)
        self.assertEqual(self.status()['scenarioRevision'], first['scenarioRevision'])
        self.run_cli('quality', 'bad', '104.smoke', 'mms.temperature')
        mixed = self.wait_status(lambda status: all(point['quality'] == ('bad' if point['id'] in {'104.smoke', 'mms.temperature'} else 'good')
            for device in status['devices'] for point in device['points']))
        self.assertEqual(set(mixed['badQualityPoints']), {'104.smoke', 'mms.temperature'})
        self.assertTrue(all(device['online'] for device in mixed['devices']))
        self.run_cli('quality', 'bad', '104.smoke', 'unknown', success=False)
        self.assertEqual(set(self.status()['badQualityPoints']), {'104.smoke', 'mms.temperature'})
        self.run_cli('quality', 'good', '104.smoke')
        self.wait_status(lambda status: status['badQualityPoints'] == ['mms.temperature'])
        self.run_cli('scenario', 'normal')
        self.wait_status(lambda status: not status['badQualityPoints'])
        self.run_cli('set', 'mms.temperature', '28.5')
        self.wait_status(lambda status: any(point['id'] == 'mms.temperature' and point['value'] == 28.5
            for device in status['devices'] for point in device['points']))
        self.run_cli('clear', '--point', 'mms.temperature')
        invalid = json.loads((self.root / 'scenario.json').read_text())
        invalid['revision'] += 1; invalid['overrides'] = {'mms.smoke': 123}
        (self.root / 'scenario.json').write_text(json.dumps(invalid))
        self.wait_status(lambda status: bool(status['lastScenarioError']))
        self.run_cli('scenario', 'normal')
        self.wait_status(lambda status: not status['lastScenarioError'])
        self.run_cli('scenario', 'offline', '--device', 'unknown', success=False)
        self.run_cli('scenario', 'offline', '--device', 'auxmms')
        self.wait_status(lambda status: status['ready'] and status['devices'][0]['online'] and not status['devices'][1]['online'])
        self.run_cli('scenario', 'normal')
        self.wait_status(lambda status: status['ready'] and all(device['online'] for device in status['devices']))
        # Force a rotation using a real subsequent scenario event.
        (self.root / 'simulator.log').write_bytes(b'x' * (1024 * 1024 + 1))
        self.run_cli('scenario', 'bad-quality')
        self.wait_status(lambda status: all(point['quality'] == 'bad' for device in status['devices'] for point in device['points']))
        self.assertTrue((self.root / 'simulator.log.1').exists())
        self.assertLess((self.root / 'simulator.log').stat().st_size, 1024 * 1024 + 8192)
        self.run_cli('stop')
        stopped = self.status()
        self.assertFalse(stopped['running']); self.assertFalse(stopped['ready']); self.assertEqual(stopped['state'], 'stopped')
        self.run_cli('start')
        self.assertEqual(self.status()['scenario'], 'bad-quality')
        self.assertNotEqual(self.status()['pid'], first['pid'])
        self.run_cli('scenario', 'offline')
        self.wait_status(lambda status: status['ready'] and all(not device['online'] for device in status['devices']))
        self.run_cli('stop')

    def test_six_module_configuration(self):
        self.run_cli('init', '--six-modules')
        config = json.loads((self.root / 'config.json').read_text())
        self.assertEqual(len(config['devices']), 7)
        self.assertEqual(sum(len(device['points']) for device in config['devices'] if device['protocol'] == 'iec104'), 98)
        self.assertEqual(sum('alarmValue' in point for device in config['devices'] if device['protocol'] == 'iec104' for point in device['points']), 6)
        previous = (self.root / 'config.json').read_bytes()
        self.run_cli('init', success=False)
        self.assertEqual((self.root / 'config.json').read_bytes(), previous)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(); parser.add_argument('--executable', type=Path, required=True)
    args, remaining = parser.parse_known_args(); EXECUTABLE = args.executable.resolve()
    unittest.main(argv=[sys.argv[0]] + remaining)
