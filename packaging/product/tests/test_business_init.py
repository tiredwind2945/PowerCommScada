import json
import os
from pathlib import Path
import stat
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import patch

from fixtures import deploy  # adds product to sys.path
import business_init


class BusinessInitTests(unittest.TestCase):
    def setUp(self):
        # The CI sandbox maps root-owned /tmp to 65534; simulate normal root
        # ownership without weakening the production ownership check.
        actual_fstat = os.fstat
        tmp_stat = os.stat('/tmp')
        def host_fstat(fd):
            info = actual_fstat(fd)
            if (info.st_dev, info.st_ino) == (tmp_stat.st_dev, tmp_stat.st_ino):
                return SimpleNamespace(st_uid=0, st_mode=info.st_mode, st_nlink=info.st_nlink, st_size=info.st_size)
            return info
        fstat_patch = patch.object(business_init.os, 'fstat', side_effect=host_fstat)
        fstat_patch.start()
        self.addCleanup(fstat_patch.stop)
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.store = Path(self.tmp.name) / 'store'

    def provision(self):
        business_init.provision_empty(self.store, 'instance-1')

    def test_new_store_and_grant_have_expected_identity_and_permissions(self):
        self.provision()
        self.assertEqual(stat.S_IMODE(self.store.stat().st_mode), 0o700)
        result = business_init.grant_first_admin(self.store, 'instance-1', 'user-real', '7', valid_for_seconds=300)
        grant = json.loads((self.store / 'grants.json').read_text())['grants'][0]
        self.assertEqual((grant['instanceId'], grant['subjectId'], grant['authzVersion'], grant['permission']),
                         ('instance-1', 'user-real', '7', 'deployment.manage'))
        self.assertEqual(grant['grantId'], result['grantId'])
        self.assertEqual(json.loads((self.store / 'grant-result.json').read_text())['result'], 'issued')
        for path in self.store.iterdir():
            self.assertEqual(stat.S_IMODE(path.stat().st_mode), 0o600)
            self.assertEqual(path.stat().st_uid, os.geteuid())
            self.assertEqual(path.stat().st_nlink, 1)

    def test_existing_store_never_adopted_and_grant_never_reissued(self):
        self.provision()
        with self.assertRaises(FileExistsError):
            self.provision()
        business_init.grant_first_admin(self.store, 'instance-1', 'user-1', '1')
        original = (self.store / 'grants.json').read_bytes()
        with self.assertRaises(ValueError):
            business_init.grant_first_admin(self.store, 'instance-1', 'user-1', '1')
        self.assertEqual((self.store / 'grants.json').read_bytes(), original)

    def test_nonempty_or_invalid_state_never_receives_grant(self):
        self.provision()
        state = self.store / 'state.json'
        for contents in ('{"schemaVersion":1,"instanceId":"instance-1","business":"forward","version":"1","operations":[]}',
                         '{"schemaVersion":1,"schemaVersion":1}', '{'):
            state.write_text(contents)
            with self.assertRaises(ValueError):
                business_init.grant_first_admin(self.store, 'instance-1', 'user-1', '1')
            self.assertFalse((self.store / 'grants.json').exists())

    def test_partial_grant_attempt_is_preserved_and_not_retried(self):
        self.provision()
        original = business_init._write_new
        def fail_grant(fd, name, *args):
            if name.startswith('.grant-'):
                raise OSError('simulated interruption')
            return original(fd, name, *args)
        with patch.object(business_init, '_write_new', side_effect=fail_grant):
            with self.assertRaises(OSError):
                business_init.grant_first_admin(self.store, 'instance-1', 'user-1', '1')
        self.assertTrue((self.store / 'grant-intent.json').exists())
        self.assertFalse((self.store / 'grants.json').exists())
        with self.assertRaises(ValueError):
            business_init.grant_first_admin(self.store, 'instance-1', 'user-1', '1')

    def test_uncertain_post_grant_fsync_is_never_reissued(self):
        self.provision()
        actual_fsync = os.fsync
        def fail_after_grant(fd):
            if (self.store / 'grants.json').exists():
                raise OSError('simulated fsync failure')
            return actual_fsync(fd)
        with patch.object(business_init.os, 'fsync', side_effect=fail_after_grant):
            with self.assertRaises(OSError):
                business_init.grant_first_admin(self.store, 'instance-1', 'user-1', '1')
        self.assertTrue((self.store / 'grants.json').exists())
        self.assertFalse((self.store / 'grant-result.json').exists())
        with self.assertRaises(ValueError):
            business_init.grant_first_admin(self.store, 'instance-1', 'user-1', '1')

    def test_lock_conflict_symlink_and_invalid_authorization_are_rejected(self):
        self.provision()
        import fcntl
        with (self.store / 'state.lock').open('r+') as lock:
            fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
            with self.assertRaises(BlockingIOError):
                business_init.grant_first_admin(self.store, 'instance-1', 'user-1', '1')
        for version in ('0', '01', '18446744073709551616'):
            with self.assertRaises(ValueError):
                business_init.grant_first_admin(self.store, 'instance-1', 'user-1', version)
        state = self.store / 'state.json'
        state.unlink()
        state.symlink_to('/dev/null')
        with self.assertRaises(OSError):
            business_init.grant_first_admin(self.store, 'instance-1', 'user-1', '1')
        self.assertFalse((self.store / 'grants.json').exists())


if __name__ == '__main__':
    unittest.main()
