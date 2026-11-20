import hashlib
import json
import os
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from instance_backup import BackupError, CHUNK
from instance_tasks import TaskStore, UploadStore

ALLOW = lambda: True

class DurableTasks(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.root = Path(self.temp.name)
        self.tasks = TaskStore(self.root)
    def tearDown(self):
        self.temp.cleanup()
    def test_retry_and_conflict(self):
        task = self.tasks.create('request-1', 'restore', {'sha256': 'a'*64, 'version': 3}, control=ALLOW)
        self.assertEqual(task, self.tasks.create('request-1', 'restore', task['binding'], control=ALLOW))
        with self.assertRaisesRegex(BackupError, 'REQUEST_CONFLICT'):
            self.tasks.create('request-1', 'restore', {'version': 4}, control=ALLOW)
        with self.assertRaisesRegex(BackupError, 'UNRESOLVED_TASK'):
            self.tasks.create('request-2', 'backup', {}, control=ALLOW)
    def test_compare_and_swap_and_revocation(self):
        self.tasks.create('request-1', 'backup', {}, control=ALLOW)
        with self.assertRaisesRegex(BackupError, 'VERSION_CONFLICT'):
            self.tasks.advance('request-1', 2, 'freezing', control=ALLOW)
        calls = iter([True, True, False])
        with self.assertRaisesRegex(BackupError, 'UNAUTHORIZED'):
            self.tasks.advance('request-1', 1, 'freezing', control=lambda: next(calls))
        self.assertEqual(self.tasks.read('request-1', control=ALLOW)['phase'], 'created')
    def test_crash_does_not_repeat_install_or_activation(self):
        value = self.tasks.create('restore-1', 'restore', {}, control=ALLOW)
        for phase in ['freezing', 'installing', 'verifying', 'switching', 'pending_activation', 'activating']:
            value = self.tasks.advance('restore-1', value['version'], phase, control=ALLOW)
        recovered = TaskStore(self.root).recover_interrupted(control=ALLOW)
        self.assertEqual(recovered[0]['result']['interruptedPhase'], 'activating')
        self.assertEqual(recovered[0]['phase'], 'interrupted')
        self.assertEqual(TaskStore(self.root).recover_interrupted(control=ALLOW), [])
        with self.assertRaisesRegex(BackupError, 'TRANSITION_INVALID'):
            self.tasks.advance('restore-1', recovered[0]['version'], 'activating', control=ALLOW)
    def test_pending_activation_preserved_and_cannot_cancel(self):
        value = self.tasks.create('restore-1', 'restore', {}, control=ALLOW)
        for phase in ['freezing', 'installing', 'verifying', 'switching', 'pending_activation']:
            value = self.tasks.advance('restore-1', value['version'], phase, control=ALLOW)
        self.assertEqual(self.tasks.recover_interrupted(control=ALLOW), [])
        with self.assertRaisesRegex(BackupError, 'CANNOT_CANCEL'):
            self.tasks.cancel('restore-1', value['version'], control=ALLOW)
    def test_cancel_requires_worker_receipt(self):
        value = self.tasks.create('backup-1', 'backup', {}, control=ALLOW)
        value = self.tasks.cancel('backup-1', value['version'], control=ALLOW)
        self.assertTrue(value['cancelRequested'])
        with self.assertRaisesRegex(BackupError, 'CANCEL_REQUESTED'):
            self.tasks.advance('backup-1', value['version'], 'freezing', control=ALLOW)
        result = self.tasks.advance('backup-1', value['version'], 'cancelled', control=ALLOW)
        self.assertEqual(result['phase'], 'cancelled')

class DurableUploads(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.root = Path(self.temp.name)
        self.uploads = UploadStore(self.root)
        self.data = os.urandom(CHUNK+31)
        self.sha = hashlib.sha256(self.data).hexdigest()
    def tearDown(self):
        self.temp.cleanup()
    def append(self, offset, block):
        return self.uploads.append('upload-1', offset, block, hashlib.sha256(block).hexdigest(), control=ALLOW)
    def create(self):
        return self.uploads.create('upload-1', len(self.data), self.sha, control=ALLOW)
    def test_chunks_retry_complete_restart(self):
        value = self.create()
        self.assertEqual(value, self.create())
        first = self.append(0, self.data[:CHUNK])
        self.assertEqual(first, self.append(0, self.data[:CHUNK]))
        self.uploads = UploadStore(self.root)
        self.assertEqual(first, self.uploads.read('upload-1', control=ALLOW))
        self.append(CHUNK, self.data[CHUNK:])
        self.assertEqual(self.uploads.complete('upload-1', control=ALLOW)['phase'], 'complete')
        self.assertEqual((self.root/'upload-1.zip').read_bytes(), self.data)
        self.assertEqual(self.append(0, self.data[:CHUNK])['phase'], 'complete')
    def test_partial_or_conflicting_chunks(self):
        self.create()
        with self.assertRaisesRegex(BackupError, 'INCOMPLETE'):
            self.uploads.complete('upload-1', control=ALLOW)
        with self.assertRaisesRegex(BackupError, 'OFFSET_CONFLICT'):
            self.append(1, self.data[:10])
        self.append(0, self.data[:10])
        with self.assertRaisesRegex(BackupError, 'RETRY_CONFLICT'):
            self.append(0, b'x'*10)
    def test_crash_before_ack_discards_only_unacknowledged_bytes(self):
        self.create()
        self.append(0, self.data[:10])
        with patch('instance_tasks.atomic', side_effect=OSError('simulated fsync failure')):
            with self.assertRaises(OSError):
                self.append(10, self.data[10:100])
        self.assertEqual(self.uploads.read('upload-1', control=ALLOW)['offset'], 10)
        self.append(10, self.data[10:CHUNK])
        self.append(CHUNK, self.data[CHUNK:])
        self.assertEqual(self.uploads.complete('upload-1', control=ALLOW)['phase'], 'complete')
    def test_whole_digest_and_chunk_digest(self):
        self.create()
        with self.assertRaisesRegex(BackupError, 'CHUNK_DIGEST_MISMATCH'):
            self.uploads.append('upload-1', 0, b'bad', '0'*64, control=ALLOW)
        self.append(0, b'x'*CHUNK)
        self.append(CHUNK, b'x'*31)
        with self.assertRaisesRegex(BackupError, 'UPLOAD_DIGEST_MISMATCH'):
            self.uploads.complete('upload-1', control=ALLOW)
    def test_symlink_and_revocation_rejected(self):
        self.create()
        path = self.root/'upload-1.zip'
        path.unlink(); path.symlink_to(self.root/'upload-1.json')
        with self.assertRaises(OSError):
            self.append(0, self.data[:10])
        with self.assertRaisesRegex(BackupError, 'UNAUTHORIZED'):
            self.uploads.read('upload-1', control=lambda: False)
    def test_size_capacity_and_path_traversal(self):
        with self.assertRaisesRegex(BackupError, 'ID_INVALID'):
            self.uploads.create('../escape', 1, self.sha, control=ALLOW)
        with self.assertRaisesRegex(BackupError, 'SIZE_LIMIT'):
            self.uploads.create('large', self.uploads.limits.archive+1, self.sha, control=ALLOW)
        usage = type('Usage', (), {'free': 0})()
        with patch('instance_tasks.shutil.disk_usage', return_value=usage):
            with self.assertRaisesRegex(BackupError, 'SPACE_INSUFFICIENT'):
                self.create()
    def test_orphan_creation_and_guarded_cleanup(self):
        path = self.root/'upload-1.zip'
        path.touch(mode=0o600)
        self.create()
        with self.assertRaisesRegex(BackupError, 'UNAUTHORIZED'):
            self.uploads.discard('upload-1', self.sha, control=ALLOW, unreferenced=lambda: False)
        self.assertTrue(path.exists())
        self.uploads.discard('upload-1', self.sha, control=ALLOW, unreferenced=ALLOW)
        self.assertFalse(path.exists())
        self.create()

if __name__ == '__main__':
    unittest.main()
