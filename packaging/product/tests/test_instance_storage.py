import copy
import fcntl
import os
from pathlib import Path
import sqlite3
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from instance_backup import BackupError
from instance_storage import GenerationStore, snapshot_sqlite


class InstanceStorageTests(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory()
        self.addCleanup(self.temporary.cleanup)
        self.root = Path(self.temporary.name)
        self.allowed = lambda: True
        self.guards = {"control": self.allowed, "maintenance": self.allowed}
        (self.root/'old').mkdir(mode=0o700)
        (self.root/'new').mkdir(mode=0o700)
        self.old = {"id": "old", "database": {"driver": "mysql", "binding": "old_db"},
                    "dataDirectory": str(self.root/'old'), "business": "auxiliary", "instanceId": "instance",
                    "identityDomainId": "domain", "digest": "1"*64}
        self.new = {**self.old, "id": "new", "database": {"driver": "mysql", "binding": "new_db"},
                    "dataDirectory": str(self.root/'new'), "digest": "2"*64}
        self.store = GenerationStore(self.root)

    def pending(self):
        self.store.initialize(self.old, **self.guards)
        self.store.stage(self.new, 1, 'restore-1', **self.guards)
        return self.store.switch_verified(2, 'restore-1', self.new['digest'], **self.guards)

    def test_sqlite_snapshot_includes_committed_wal_and_drafts(self):
        source = self.root/'live.sqlite'
        database = sqlite3.connect(source)
        self.addCleanup(database.close)
        database.execute('PRAGMA journal_mode=WAL')
        database.execute('PRAGMA user_version=2')
        database.execute('CREATE TABLE drafts (id TEXT, payload BLOB)')
        database.execute('INSERT INTO drafts VALUES (?, ?)', ('draft-1', b'\x00\xffpayload'))
        database.commit()
        self.assertTrue(Path(str(source)+'-wal').exists())
        destination = self.root/'snapshot.sqlite'
        metadata = snapshot_sqlite(source, destination, control=self.allowed)
        self.assertEqual(metadata['userVersion'], 2)
        restored = sqlite3.connect(destination)
        self.addCleanup(restored.close)
        self.assertEqual(restored.execute('SELECT * FROM drafts').fetchall(), [('draft-1', b'\x00\xffpayload')])
        database.execute('INSERT INTO drafts VALUES (?, ?)', ('draft-2', b'next'))
        database.commit()
        self.assertEqual(restored.execute('SELECT COUNT(*) FROM drafts').fetchone(), (1,))
        self.assertEqual(destination.stat().st_mode & 0o777, 0o600)

    def test_sqlite_rejects_limits_corruption_cancellation_and_overwrite(self):
        source = self.root/'source.sqlite'
        source.write_bytes(b'not a database')
        destination = self.root/'candidate.sqlite'
        with self.assertRaises(BackupError):
            snapshot_sqlite(source, destination, control=self.allowed)
        self.assertFalse(destination.exists())
        source.unlink()
        db = sqlite3.connect(source)
        db.execute('CREATE TABLE test (id INTEGER)')
        db.close()
        for kwargs in ({'maximum_bytes': 1, 'control': self.allowed}, {'control': lambda: False}):
            with self.assertRaises(BackupError):
                snapshot_sqlite(source, destination, **kwargs)
        destination.write_bytes(b'keep')
        with self.assertRaises(BackupError):
            snapshot_sqlite(source, destination, control=self.allowed)
        self.assertEqual(destination.read_bytes(), b'keep')

    def test_atomic_switch_and_pre_activation_rollback(self):
        pending = self.pending()
        self.assertEqual(pending['phase'], 'pending_activation')
        self.assertEqual(pending['active'], self.new)
        self.assertEqual(pending['rollback'], self.old)
        value = self.store.rollback(3, 'rollback-1', **self.guards)
        self.assertEqual(value['active'], self.old)
        self.assertEqual(value['rollback'], self.new)
        self.assertTrue((self.root/'old').exists())
        self.assertTrue((self.root/'new').exists())

    def test_restarted_activating_never_replays_or_rolls_back(self):
        self.pending()
        self.store.claim_activation(3, 'activate-1', **self.guards)
        restarted = GenerationStore(self.root)
        value = restarted.read(control=self.allowed)
        self.assertEqual(value['phase'], 'activating')
        with self.assertRaises(BackupError):
            restarted.claim_activation(4, 'activate-1', **self.guards)
        with self.assertRaises(BackupError):
            restarted.rollback(4, 'rollback-1', **self.guards)
        value = restarted.record_activation(4, 'activate-1', 'waiting_nodes', control=self.allowed)
        self.assertEqual(value['phase'], 'waiting_nodes')
        value = restarted.record_activation(5, 'activate-1', 'ready', control=self.allowed)
        self.assertEqual(value['phase'], 'ready')

    def test_cas_digest_permissions_and_maintenance_rechecked(self):
        self.store.initialize(self.old, **self.guards)
        with self.assertRaises(BackupError):
            self.store.stage(self.new, 0, 'restore-1', **self.guards)
        with self.assertRaises(BackupError):
            self.store.stage(self.new, 1, 'restore-1', control=self.allowed, maintenance=lambda: False)
        self.store.stage(self.new, 1, 'restore-1', **self.guards)
        with self.assertRaises(BackupError):
            self.store.switch_verified(2, 'restore-1', '0'*64, **self.guards)
        calls = 0
        def expires():
            nonlocal calls
            calls += 1
            return calls == 1
        with self.assertRaises(BackupError):
            self.store.switch_verified(2, 'restore-1', '2'*64, control=self.allowed, maintenance=expires)
        self.assertEqual(self.store.read(control=self.allowed)['active'], self.old)

    def test_candidate_must_use_distinct_database_and_directory(self):
        self.store.initialize(self.old, **self.guards)
        for key in ('database', 'dataDirectory', 'id'):
            candidate = {**self.new, key: self.old[key]}
            with self.assertRaises(BackupError):
                self.store.stage(candidate, 1, 'restore-1', **self.guards)
        candidate = {**self.new, 'business': 'central'}
        with self.assertRaises(BackupError):
            self.store.stage(candidate, 1, 'restore-1', **self.guards)

    def test_crash_before_or_after_replace_keeps_whole_descriptor(self):
        self.store.initialize(self.old, **self.guards)
        self.store.stage(self.new, 1, 'restore-1', **self.guards)
        with patch('instance_storage.os.replace', side_effect=OSError('injected before replace')):
            with self.assertRaises(OSError):
                self.store.switch_verified(2, 'restore-1', '2'*64, **self.guards)
        self.assertEqual(self.store.read(control=self.allowed)['active'], self.old)
        with patch('instance_storage.sync_directory', side_effect=OSError('injected after replace')):
            with self.assertRaises(OSError):
                self.store.switch_verified(2, 'restore-1', '2'*64, **self.guards)
        state = GenerationStore(self.root).read(control=self.allowed)
        self.assertEqual(state['active'], self.new)
        self.assertEqual(state['rollback'], self.old)
        self.assertEqual(state['phase'], 'pending_activation')

    def test_parallel_coordinator_is_rejected(self):
        self.store.initialize(self.old, **self.guards)
        with (self.root/'generation.lock').open('r+b') as lock:
            fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
            with self.assertRaisesRegex(BackupError, 'BUSY'):
                self.store.read(control=self.allowed)


if __name__ == '__main__':
    unittest.main()
