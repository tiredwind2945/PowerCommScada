"""Read-only trial isolation checks; no services or database are started."""
import importlib.util
import json
from pathlib import Path
import tempfile
import unittest
import subprocess
import sys
from unittest.mock import patch

spec = importlib.util.spec_from_file_location('auxiliary_runner', Path(__file__).with_name('run_auxiliary_demo.py'))
runner = importlib.util.module_from_spec(spec)
spec.loader.exec_module(runner)


class ReadOnlyTrialTests(unittest.TestCase):
    def manifest(self):
        return {'schemaVersion': 1, 'scenarioProfile': 'specialized-monitoring',
                'purpose': 'simulation', 'readOnly': True,
                'modules': {'security': '安防', 'monitoring': '专业监测', 'power': '电源'},
                'origin': 'http://127.0.0.1:18001',
                'channels': [{'module': m, 'channelId': 'spec-' + m, 'port': 18002 + i}
                             for i, m in enumerate(('security', 'monitoring', 'power'))]}

    def test_new_profile_is_explicitly_read_only(self):
        runner.validate_trial(self.manifest(), 'specialized-monitoring', {'httpPort': 18001, 'mysqlPort': 18020, 'ingressPort': 18021})
        self.assertTrue(runner.PROFILES['specialized-monitoring']['readOnly'])
        self.assertTrue(runner.PROFILES['fire-monitoring']['readOnly'])
        self.assertTrue(runner.PROFILES['counter-input']['readOnly'])
        self.assertTrue(runner.PROFILES['counter-input']['nodeSimulator'])
        self.assertFalse(runner.PROFILES['six-module']['readOnly'])
        for key, value in [('readOnly', False), ('purpose', 'field'), ('schemaVersion', 2),
                           ('scenarioProfile', 'six-module')]:
            manifest = self.manifest()
            manifest[key] = value
            with self.assertRaises(RuntimeError):
                runner.validate_trial(manifest, 'specialized-monitoring')

    def test_ports_origin_and_complete_module_allocation(self):
        invalid = []
        manifest = self.manifest()
        manifest['origin'] = 'http://192.0.2.1:18001'
        invalid.append(manifest)
        manifest = self.manifest()
        manifest['channels'][1]['port'] = manifest['channels'][0]['port']
        invalid.append(manifest)
        manifest = self.manifest()
        manifest['channels'][1]['module'] = 'security'
        invalid.append(manifest)
        manifest = self.manifest()
        manifest['channels'][0]['channelId'] = 'aux-security'
        invalid.append(manifest)
        for manifest in invalid:
            with self.assertRaises(RuntimeError):
                runner.validate_trial(manifest, 'specialized-monitoring', {'httpPort': 18001, 'mysqlPort': 18020, 'ingressPort': 18021})

    def test_reuse_rejects_each_enabled_control_flag_without_rewriting(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            (root / 'manifest.json').write_text(json.dumps(self.manifest()))
            (root / 'secrets.json').write_text(json.dumps({'httpPort': 18001, 'mysqlPort': 18020, 'ingressPort': 18021}))
            for flag in runner.CONTROL_FLAGS:
                saved = json.dumps({'control': {flag: True}})
                (root / 'server.json').write_text(saved)
                with self.assertRaises(RuntimeError):
                    runner.check_existing_trial(root, 'specialized-monitoring')
                self.assertEqual((root / 'server.json').read_text(), saved)
            (root / 'server.json').write_text(json.dumps({'control': dict.fromkeys(runner.CONTROL_FLAGS, False)}))
            runner.check_existing_trial(root, 'specialized-monitoring')
            (root / 'forward').mkdir()
            (root / 'forward' / 'simulation.sqlite').touch()
            with self.assertRaises(RuntimeError):
                runner.check_existing_trial(root, 'specialized-monitoring')
            (root / 'server.json').unlink()
            with self.assertRaises(RuntimeError):
                runner.check_existing_trial(root, 'specialized-monitoring')
            (root / 'forward' / 'simulation.sqlite').unlink()
            for name in ('protocol.sqlite', 'protocol-control.sqlite'):
                journal = root / 'forward' / name
                journal.touch()
                with self.assertRaises(RuntimeError):
                    runner.check_existing_trial(root, 'specialized-monitoring')
                journal.unlink()

    def test_incomplete_or_other_profile_cannot_be_reinitialized(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            (root / 'secrets.json').write_text('{}')
            with self.assertRaises(RuntimeError):
                runner.check_existing_trial(root, 'specialized-monitoring')
            (root / 'manifest.json').write_text(json.dumps(self.manifest()))
            (root / 'secrets.json').write_text(json.dumps({'httpPort': 18001, 'mysqlPort': 18020, 'ingressPort': 18021}))
            with self.assertRaises(RuntimeError):
                runner.check_existing_trial(root, 'fire-monitoring')

    def test_stop_cannot_target_another_trial_or_reused_pid(self):
        root = Path('/tmp/owned-specialized-trial')
        command = ['python3', str(Path(runner.__file__).resolve()), '_serve', '--state-dir', str(root)]
        with patch.object(runner, 'process_identity', return_value=(command, '12345')):
            self.assertTrue(runner.owns_supervisor(root, {'pid': 42, 'processStartTime': '12345'}))
            self.assertFalse(runner.owns_supervisor(root, {'pid': 42, 'processStartTime': 'old-pid'}))
            self.assertFalse(runner.owns_supervisor(Path('/tmp/another-window'), {'pid': 42, 'processStartTime': '12345'}))
            self.assertFalse(runner.owns_supervisor(root, {'pid': 42}))

    def test_all_ports_are_allocated_without_collision(self):
        allocated = {18001}
        with patch.object(runner, 'port', side_effect=[18001, 18002, 18002, 18003]):
            self.assertEqual(runner.allocate_port(allocated), 18002)
            self.assertEqual(runner.allocate_port(allocated), 18003)
        manifest = self.manifest()
        with self.assertRaises(RuntimeError):
            runner.validate_trial(manifest, 'specialized-monitoring', {'httpPort': 18001, 'mysqlPort': 18002, 'ingressPort': 18021})

    def test_failed_start_stops_managed_provisioning_and_preserves_other_instances(self):
        command = [sys.executable, '-c', 'import time; time.sleep(30)']
        other = subprocess.Popen(command)
        try:
            with tempfile.TemporaryDirectory() as temporary:
                provision = runner.launch(command, Path(temporary), 'provision')
                runner.stop_children()
                self.assertIsNotNone(provision.poll())
                self.assertIsNone(other.poll())
                self.assertEqual(runner.CHILDREN, [])
        finally:
            other.terminate()
            other.wait(timeout=5)


if __name__ == '__main__':
    unittest.main()
