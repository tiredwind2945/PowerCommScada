#!/usr/bin/env python3
"""Fault/permission/continuation tests for host maintenance, not business actions."""
import hashlib
import json
import os
import pathlib
import shutil
import subprocess
import sys
import tempfile
import time
import unittest
import uuid
from unittest import mock

ROOT = pathlib.Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools/ops'))
import audit_maintenance as maintenance


class FakeNative:
    def __init__(self):
        self.rows = [1, 2, 3, 4, 5]
        self.retired = set()
        self.calls = []
        self.fail_after_commit = False

    def __call__(self, config, operation, arguments, deadline):
        self.calls.append(operation)
        args = dict(zip(arguments[::2], arguments[1::2]))
        if operation == 'archive':
            after = int(args['--after-sequence'])
            page = [row for row in self.rows if row > after][:2]
            through = page[-1] if page else after
            value = {'archiveId': str(uuid.uuid4()), 'afterSequence': str(after),
                     'scannedThrough': str(through), 'hasMore': any(row > through for row in self.rows),
                     'cleanupEnabled': json.loads(pathlib.Path(config['policyFile']).read_text())['cleanupEnabled'],
                     'rows': page}
            path = pathlib.Path(args['--output'])
            path.write_bytes(maintenance.canonical(value));path.chmod(0o600)
        else:
            data = pathlib.Path(args['--input']).read_bytes()
            assert hashlib.sha256(data).hexdigest() == args['--expected-sha256']
            value = json.loads(data)
        data = maintenance.canonical(value)
        report = {'schemaVersion': 1, 'archiveId': value['archiveId'], 'archiveSha256': maintenance.sha(data),
                  'targetSha256': maintenance.sha(maintenance.canonical(['mysql', config['host'].lower(), config['port'], config['database']])),
                  **{key: value[key] for key in ('afterSequence', 'scannedThrough', 'hasMore', 'cleanupEnabled')},
                  'recordCount': len(value['rows'])}
        if operation == 'prune':
            fresh = set(value['rows']) - self.retired
            self.retired.update(fresh)
            if self.fail_after_commit:
                self.fail_after_commit = False
                raise maintenance.MaintenanceError('NATIVE_PRUNE_FAILED')
            report['retiredCount'] = len(fresh)
        return report


class MaintenanceTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix='audit-maintenance-test-')
        self.addCleanup(self.temp.cleanup)
        self.root = pathlib.Path(self.temp.name)
        self.work = self.root / 'work';self.work.mkdir(mode=0o700)
        self.policy = self.root / 'policy.json';self.policy.write_text('{"cleanupEnabled":true}');self.policy.chmod(0o600)
        self.exe = self.root / 'retention';self.exe.write_text('#!/usr/bin/python3\n');self.exe.chmod(0o700)
        self.config = json.loads((ROOT / 'config/audit-maintenance.example.json').read_text())
        self.config.update(enabled=True, workDirectory=str(self.work), policyFile=str(self.policy),
                           retentionExecutable=str(self.exe), minimumFreeBytes=0, maximumBatches=1)
        self.config_file = self.root / 'config.json'
        self.save_config()
        self.native = FakeNative()
        self.patch = mock.patch.object(maintenance, 'native', self.native);self.patch.start();self.addCleanup(self.patch.stop)
        self.environment = mock.patch.dict(os.environ, {self.config['passwordEnvironment']: 'secret-not-for-output'})
        self.environment.start();self.addCleanup(self.environment.stop)

    def save_config(self):
        self.config_file.write_text(json.dumps(self.config));self.config_file.chmod(0o600)

    def test_closed_config_disabled_and_private_files(self):
        self.assertTrue(maintenance.config_from(str(self.config_file))['enabled'])
        for key, value in [('unexpected', 1), ('maximumBatches', True), ('maximumDurationSeconds', 0), ('workDirectory', '/tmp/../tmp')]:
            original = dict(self.config);self.config[key] = value;self.save_config()
            with self.assertRaises((ValueError, maintenance.MaintenanceError)):
                maintenance.config_from(str(self.config_file))
            self.config = original
        self.config['enabled'] = False
        self.assertEqual(maintenance.run(self.config)['status'], 'disabled')
        self.assertEqual(self.native.calls, [])
        self.save_config();self.config_file.chmod(0o644)
        with self.assertRaises(maintenance.MaintenanceError):maintenance.config_from(str(self.config_file))

    def test_bounded_resume_and_full_rescan(self):
        self.native.rows = [1, 3, 4, 5, 6]
        first = maintenance.run(self.config)
        self.assertEqual((first['status'], first['batches'], first['afterSequence']), ('budget', 1, '3'))
        self.assertEqual(maintenance.run(self.config)['afterSequence'], '5')
        done = maintenance.run(self.config)
        self.assertTrue(done['sweepComplete']);self.assertEqual(done['afterSequence'], '0')
        self.assertEqual(self.native.retired, {1, 3, 4, 5, 6})
        # A new sweep revisits lower rows; the real repository also permits late lower commits.
        self.native.rows.insert(1, 2)
        self.assertEqual(maintenance.run(self.config)['afterSequence'], '2')
        self.assertIn(2, self.native.retired)
        pins = list(self.work.glob('*.pin.json'));self.assertEqual(len(pins), 4)
        for pin in pins:
            value = json.loads(pin.read_bytes())
            self.assertEqual(value['archiveSha256'], maintenance.sha((self.work / value['archiveFile']).read_bytes()))
            self.assertEqual(pin.stat().st_mode & 0o777, 0o600)

    def test_unknown_prune_result_retries_same_evidence(self):
        self.native.fail_after_commit = True
        failed = maintenance.run(self.config)
        self.assertEqual(failed['status'], 'failed');self.assertTrue(failed['pendingArchive'])
        before = list(self.work.glob('batch-*.json'))
        repeated = maintenance.run(self.config)
        self.assertEqual(repeated['retiredCount'], 0)
        self.assertEqual(repeated['afterSequence'], '2')
        self.assertEqual(list(self.work.glob('batch-*.json')), before)
        self.assertEqual(self.native.calls.count('archive'), 1)

    def test_pending_policy_change_and_corruption_do_not_advance(self):
        self.native.fail_after_commit = True;maintenance.run(self.config)
        original = self.policy.read_bytes();self.policy.write_bytes(original + b' ')
        result = maintenance.run(self.config)
        self.assertEqual(result['reasonCode'], 'PENDING_POLICY_CHANGED');self.assertTrue(result['pendingArchive'])
        self.policy.write_bytes(original)
        state = json.loads((self.work / 'state.json').read_bytes())
        archive = self.work / state['pending']['archiveFile'];archive.write_bytes(b'changed')
        calls = len(self.native.calls)
        result = maintenance.run(self.config)
        self.assertEqual(result['reasonCode'], 'PENDING_ARCHIVE_CHANGED')
        self.assertEqual(result['afterSequence'], '0');self.assertEqual(len(self.native.calls), calls)

    def test_preview_never_prunes_and_rebinding_is_refused(self):
        self.policy.write_text('{"cleanupEnabled":false}')
        maintenance.run(self.config)
        self.assertNotIn('prune', self.native.calls)
        self.config['database'] = 'different_database'
        result = maintenance.run(self.config)
        self.assertEqual(result['reasonCode'], 'CHECKPOINT_INVALID_OR_REBOUND')
        self.assertNotIn('prune', self.native.calls)

    def test_capacity_and_lock_do_not_run_children(self):
        large = self.work / 'preserved-evidence';large.touch(mode=0o600)
        with large.open('r+b') as stream:stream.truncate(self.config['maximumWorkBytes'])
        result = maintenance.run(self.config)
        self.assertEqual(result['reasonCode'], 'WORK_CAPACITY');self.assertEqual(self.native.calls, [])
        large.unlink()
        with maintenance.audit_spool.locked(self.work):
            with self.assertRaises(BlockingIOError):maintenance.run(self.config)
        self.assertEqual(self.native.calls, [])

    def test_deadline_preserves_pending_and_policy_change_restarts_finished_cursor(self):
        self.patch.stop()
        with mock.patch.object(maintenance, 'native', side_effect=lambda c, op, args, deadline:
                               self.native(c, op, args, deadline) if op == 'archive' else (_ for _ in ()).throw(maintenance.BudgetReached())):
            result = maintenance.run(self.config)
        self.assertEqual(result['status'], 'budget');self.assertTrue(result['pendingArchive'])
        self.patch.start();maintenance.run(self.config)
        self.policy.write_bytes(self.policy.read_bytes() + b' ')
        maintenance.run(self.config)
        # A completed cursor of 2 starts from zero after a policy change, then scans to 2 again.
        self.assertEqual(json.loads((self.work / 'state.json').read_bytes())['afterSequence'], '2')

    def test_native_child_output_limit_and_timeout(self):
        self.patch.stop()
        self.exe.write_text('#!/usr/bin/python3\nprint("SECRET" * 2000)\n')
        with self.assertRaisesRegex(maintenance.MaintenanceError, '^CHILD_OUTPUT_LIMIT$'):
            maintenance.native(self.config, 'verify', [], time.monotonic() + 2)
        self.exe.write_text('#!/usr/bin/python3\nimport time\ntime.sleep(5)\n')
        started = time.monotonic()
        with self.assertRaisesRegex(maintenance.MaintenanceError, '^CHILD_TIMEOUT$'):
            maintenance.native(self.config, 'verify', [], started + 0.1)
        self.assertLess(time.monotonic() - started, 2)

    def test_policy_disabled_before_prune_cannot_clean(self):
        original = self.policy.read_bytes()
        def change_policy(config, operation, arguments, deadline):
            result = self.native(config, operation, arguments, deadline)
            if operation == 'verify':self.policy.write_text('{"cleanupEnabled":false}')
            return result
        with mock.patch.object(maintenance, 'native', side_effect=change_policy):
            result = maintenance.run(self.config)
        self.assertEqual(result['reasonCode'], 'POLICY_CHANGED_BEFORE_PRUNE')
        self.assertTrue(result['pendingArchive']);self.assertEqual(self.native.retired, set())
        self.assertNotIn('prune', self.native.calls)
        self.policy.write_bytes(original)

    def test_installed_disabled_tool_uses_adjacent_contracts(self):
        installed = self.root / 'installed';installed.mkdir(mode=0o700)
        for name in ('audit_archive.py', 'audit_spool.py', 'audit_maintenance.py'):
            shutil.copyfile(ROOT / 'tools/ops' / name, installed / name)
        shutil.copyfile(ROOT / 'contracts/audit/v1/audit-event.schema.json', installed / 'audit-event.schema.json')
        shutil.copyfile(ROOT / 'contracts/audit/v1/maintenance.schema.json', installed / 'audit-maintenance.schema.json')
        self.config['enabled'] = False;self.save_config()
        result = subprocess.run([sys.executable, '-B', str(installed / 'audit_maintenance.py'), '--config', str(self.config_file)],
                                capture_output=True, text=True, timeout=5)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(json.loads(result.stdout)['status'], 'disabled')

    def test_checkpoint_and_pin_corruption_are_not_skipped(self):
        self.native.fail_after_commit = True;maintenance.run(self.config)
        state_path = self.work / 'state.json';raw = state_path.read_bytes()
        calls = len(self.native.calls)
        state_path.write_bytes(raw + b'\n')
        self.assertEqual(maintenance.run(self.config)['reasonCode'], 'CHECKPOINT_NONCANONICAL')
        state_path.write_bytes(raw)
        pending = json.loads(raw)['pending'];pin_path = self.work / (pending['archiveFile'] + '.pin.json')
        pin = json.loads(pin_path.read_bytes());pin['schemaVersion'] = True
        pin_path.write_bytes(maintenance.canonical(pin))
        self.assertEqual(maintenance.run(self.config)['reasonCode'], 'PENDING_PIN_MISMATCH')
        self.assertEqual(len(self.native.calls), calls)

    def test_delivery_spool_directory_cannot_be_reused(self):
        identity = self.work / 'identity.json';identity.write_text('{}');identity.chmod(0o600)
        with self.assertRaisesRegex(maintenance.MaintenanceError, '^WORK_DIRECTORY_IS_DELIVERY_SPOOL$'):
            maintenance.run(self.config)
        self.assertEqual(self.native.calls, [])
        self.assertFalse((self.work / 'state.json').exists())
        self.assertFalse((self.work / 'last-run.json').exists())


if __name__ == '__main__':
    unittest.main()
