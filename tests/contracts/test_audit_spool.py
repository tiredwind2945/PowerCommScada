#!/usr/bin/env python3
import copy
import fcntl
import hashlib
import importlib.util
import json
import os
import pathlib
import sys
import shutil
import subprocess
import tempfile
import unittest
sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[2] / 'tools/ops'))
import audit_spool as spool
from test_audit_archive import row


def fixture(path,journal='runtime'):
    path.mkdir(mode=0o700)
    identity = {'schemaVersion': 1, 'instanceId': 'test-instance', 'journalId': journal}
    event = row(1)
    entry = dict(identity, order='1', queuedAt='2026-11-14T00:00:00.123Z', record=event['event'], payloadSha256=event['payloadSha256'])
    for name, value in [('identity.json', identity), ('00000000000000000001.json', entry)]:
        (path/name).write_bytes(spool.audit_archive.canonical(value))
        (path/name).chmod(0o600)
    return entry


class SpoolTests(unittest.TestCase):
    def test_installed_tools_work_with_adjacent_contract_without_source_tree(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = pathlib.Path(tmp)
            installed = root/'installed'
            installed.mkdir()
            for name in ('audit_archive.py', 'audit_spool.py'):
                shutil.copyfile(pathlib.Path(spool.__file__).parent/name, installed/name)
            shutil.copyfile(spool.audit_archive.SCHEMA_PATH, installed/'audit-event.schema.json')
            for journal in ('runtime','network'):
                source=root/('source-'+journal);fixture(source,journal)
                result = subprocess.run([sys.executable, '-B', str(installed/'audit_spool.py'), 'verify', str(source),
                    '--instance', 'test-instance', '--journal', journal], check=True, capture_output=True, text=True)
                self.assertEqual(json.loads(result.stdout)['recordCount'], 1)
    def test_offline_copy_restore_digest_and_unchanged_records(self):
        with tempfile.TemporaryDirectory() as tmp:
            parent = pathlib.Path(tmp)
            source = parent/'source'
            entry = fixture(source)
            report = spool.inspect(source, 'test-instance', 'runtime')
            self.assertEqual(report['recordCount'], 1)
            self.assertEqual(spool.copy_verified(source, parent/'backup', 'test-instance', 'runtime', report['sha256']), report)
            self.assertEqual(spool.copy_verified(parent/'backup', parent/'restore', 'test-instance', 'runtime', report['sha256']), report)
            self.assertEqual(json.loads((parent/'restore/00000000000000000001.json').read_bytes()), entry)
            with self.assertRaises(ValueError): spool.inspect(source, 'test-instance', 'runtime', '0'*64)
            with self.assertRaises(FileExistsError): spool.copy_verified(source, parent/'backup', 'test-instance', 'runtime')
            with self.assertRaises(ValueError): spool.inspect(source, 'other-instance', 'runtime')

    def test_running_lock_corruption_and_incomplete_backup_refused(self):
        with tempfile.TemporaryDirectory() as tmp:
            source = pathlib.Path(tmp)/'source'
            fixture(source)
            with spool.locked(source):
                with self.assertRaises(BlockingIOError): spool.inspect(source, 'test-instance', 'runtime')
            record = source/'00000000000000000001.json'
            original = record.read_bytes()
            for data in [b'{truncated', original.replace(b'user-a', b'user-b'), original.replace(b'"order":"1"', b'"order":"2"')]:
                record.write_bytes(data)
                with self.assertRaises((ValueError, json.JSONDecodeError)): spool.inspect(source, 'test-instance', 'runtime')
            record.write_bytes(original)
            (source/'.pending-backup.tmp').touch(mode=0o600)
            with self.assertRaises(ValueError): spool.inspect(source, 'test-instance', 'runtime')

    def test_links_permissions_and_unsafe_details_refused(self):
        with tempfile.TemporaryDirectory() as tmp:
            source = pathlib.Path(tmp)/'source'
            entry = fixture(source)
            file = source/'00000000000000000001.json'
            file.chmod(0o644)
            with self.assertRaises(ValueError): spool.inspect(source, 'test-instance', 'runtime')
            file.chmod(0o600)
            link = pathlib.Path(tmp)/'hardlink'
            os.link(file, link)
            with self.assertRaises(ValueError): spool.inspect(source, 'test-instance', 'runtime')
            link.unlink()
            entry['record']['details']['password'] = 'never-log'
            entry['payloadSha256'] = hashlib.sha256(spool.audit_archive.canonical(entry['record'])).hexdigest()
            file.write_bytes(spool.audit_archive.canonical(entry))
            with self.assertRaises(ValueError): spool.inspect(source, 'test-instance', 'runtime')
            file.unlink()
            file.symlink_to(source/'identity.json')
            with self.assertRaises(OSError): spool.inspect(source, 'test-instance', 'runtime')


if __name__ == '__main__': unittest.main()
