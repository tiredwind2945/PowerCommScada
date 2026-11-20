from pathlib import Path
import copy
import hashlib
import os
import sqlite3
import sys
import tempfile
import unittest
from unittest.mock import patch
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from instance_backup import BackupError, Limits, encode, decode
from instance_host import plan_deployment, capture_host, restore_host, HostPlan

class HostFiles(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(); self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        for name in ('data', 'config', 'work'):
            (self.root/name).mkdir(mode=0o700)
        for name in ('scada', 'forward'):
            (self.root/'data'/name).mkdir(mode=0o700)
            (self.root/'config'/name).mkdir(mode=0o700)
        self.selection = self.root/'data/scada/selection'; self.selection.mkdir(mode=0o700)
        self.write(self.selection/'state.json', encode({'schemaVersion': 1, 'business': 'auxiliary'}))
        self.write(self.selection/'state.lock', b''); self.write(self.selection/'grants.json', b'not portable')
        self.write(self.root/'data/forward/applied.json', b'{"draft":"kept"}')
        (self.root/'data/forward/资源').mkdir(mode=0o700)
        (self.root/'data/forward/资源/空目录').mkdir(mode=0o700)
        self.write(self.root/'data/forward/资源/原件.csv', b'raw,original\n1,2')
        self.write(self.root/'data/forward/forwarder.lock', b'old pid')
        self.scada = {'schemaVersion': 1, 'identity': {'enabled': True,
            'mysql': {'passwordSecretRef': 'env:POWERCOMM_DATABASE_PASSWORD'},
            'passwordPepperSecretRefs': {'pepper.v1': 'env:POWERCOMM_PEPPER'}},
            'businessSelection': {'directory': str(self.selection), 'instanceId': 'instance1'}}
        self.forward = {'schemaVersion': 1, 'mode': 'managed', 'nodeId': 'node1', 'authorityId': 'center1',
            'machineId': 'machine1', 'allowFirstActivation': True,
            'scada': {'host': '127.0.0.1', 'port': 9443, 'peerName': 'localhost'}}
        for key in ('caFile', 'certificateFile', 'privateKeyFile'):
            path = self.root/'config/forward'/key
            self.write(path, ('credential-'+key).encode()); self.forward['scada'][key] = str(path)
        self.record = {'schemaVersion': 3, 'scenario': 'auxiliary', 'role': 'combined',
            'components': ['Scada', 'Forward'], 'productVersion': '1.0', 'packageId': 'test',
            'dataDir': str(self.root/'data'), 'configDir': str(self.root/'config'),
            'configRefs': {'scada': str(self.root/'config/scada/server.json'),
                          'scadaSecrets': str(self.root/'config/scada/secrets.env'),
                          'forward': str(self.root/'config/forward/runtime.json')}}
        self.write(Path(self.record['configRefs']['scada']), encode(self.scada))
        self.write(Path(self.record['configRefs']['forward']), encode(self.forward))
        self.write(Path(self.record['configRefs']['scadaSecrets']),
                   b"POWERCOMM_DATABASE_PASSWORD='must-not-export'\nPOWERCOMM_PEPPER='original pepper'\n")
        self.control = lambda: True
    def write(self, path, value):
        path.write_bytes(value); path.chmod(0o600)
    def plan(self):
        return plan_deployment(self.record, control=self.control)
    def capture(self, **kwargs):
        return capture_host(self.plan(), self.root/'work/fixed', control=self.control,
                            maintenance=self.control, **kwargs)
    def rewrite(self, catalog):
        self.write(self.root/'work/fixed/files/host/catalog.json', encode(catalog))
    def test_portable_roundtrip_and_exclusions(self):
        catalog, sources = self.capture()
        result = restore_host(self.root/'work/fixed', self.root/'work/restored', control=self.control)
        self.assertFalse(result['activationEligible'])
        self.assertEqual((self.root/'work/restored/forward-state/资源/原件.csv').read_bytes(), b'raw,original\n1,2')
        self.assertTrue((self.root/'work/restored/forward-state/资源/空目录').is_dir())
        self.assertFalse((self.root/'work/restored/business-selection/grants.json').exists())
        self.assertFalse((self.root/'work/restored/forward-state/forwarder.lock').exists())
        secret = decode((self.root/'work/restored/credentials/password-peppers').read_bytes())
        self.assertEqual(secret['values']['pepper.v1'], 'original pepper')
        self.assertTrue(all(b'must-not-export' not in source.path.read_bytes() for source in sources))
        for path in (self.root/'work/restored').rglob('*'):
            self.assertEqual(path.stat().st_mode & 0o077, 0)
    def test_sqlite_snapshot_captures_committed_wal(self):
        path = self.root/'data/forward/events.db'
        db = sqlite3.connect(path); self.addCleanup(db.close)
        db.execute('PRAGMA journal_mode=WAL'); db.execute('CREATE TABLE records(id INTEGER PRIMARY KEY, value TEXT)')
        db.execute("INSERT INTO records VALUES(17,'retained')"); db.commit()
        catalog, _ = self.capture()
        self.assertTrue(any(e['reason'] == 'sqlite_snapshot_sidecar' for e in catalog['excluded']))
        restore_host(self.root/'work/fixed', self.root/'work/restored', control=self.control)
        with sqlite3.connect(self.root/'work/restored/forward-state/events.db') as restored:
            self.assertEqual(restored.execute('SELECT * FROM records').fetchall(), [(17, 'retained')])
    def test_closed_wal_database_does_not_create_source_sidecars(self):
        path = self.root/'data/forward/events.db'
        db = sqlite3.connect(path)
        db.execute('PRAGMA journal_mode=WAL'); db.execute('CREATE TABLE retained(id INTEGER)')
        db.execute('INSERT INTO retained VALUES(7)'); db.commit(); db.close()
        before = sorted(p.name for p in path.parent.iterdir())
        self.capture()
        self.assertEqual(sorted(p.name for p in path.parent.iterdir()), before)

    def test_unknown_persistent_directory_refused(self):
        (self.root/'data/scada/new-store').mkdir(mode=0o700)
        with self.assertRaisesRegex(BackupError, 'COVERAGE_MISSING'): self.plan()
    def test_unknown_configuration_refused(self):
        self.scada['newPersistentStore'] = {'directory': '/tmp/unknown'}
        self.write(Path(self.record['configRefs']['scada']), encode(self.scada))
        with self.assertRaisesRegex(BackupError, 'COVERAGE_MISSING'): self.plan()
    def test_missing_pepper_dependency_refused(self):
        self.write(Path(self.record['configRefs']['scadaSecrets']), b"POWERCOMM_DATABASE_PASSWORD='db'\n")
        with self.assertRaisesRegex(BackupError, 'DEPENDENCY_MISSING'): self.plan()
    def test_symlink_and_hardlink_refused(self):
        path = self.root/'data/forward/link'; path.symlink_to('/etc/passwd')
        with self.assertRaisesRegex(BackupError, 'SOURCE_TYPE_INVALID'): self.capture()
        self.assertFalse((self.root/'work/fixed').exists()); path.unlink()
        os.link(self.root/'data/forward/applied.json', path)
        with self.assertRaisesRegex(BackupError, 'SOURCE_TYPE_INVALID'): self.capture()
    def test_orphan_wal_refused(self):
        self.write(self.root/'data/forward/lost.db-wal', b'data')
        with self.assertRaisesRegex(BackupError, 'ORPHAN_SQLITE'): self.capture()
    def test_limit_refused_without_publishing_partial(self):
        with self.assertRaisesRegex(BackupError, 'SIZE_LIMIT'):
            self.capture(limits=Limits(total=8))
        self.assertFalse((self.root/'work/fixed').exists())
    def test_corrupt_segment_removes_owned_candidate(self):
        catalog, _ = self.capture(); segment = catalog['files'][0]['segments'][0]
        self.write(self.root/'work/fixed'/segment['path'], b'X'*int(segment['size']))
        with self.assertRaisesRegex(BackupError, 'DIGEST_MISMATCH'):
            restore_host(self.root/'work/fixed', self.root/'work/restored', control=self.control)
        self.assertFalse((self.root/'work/restored').exists())
    def test_traversal_and_duplicate_refused_before_creation(self):
        catalog, _ = self.capture(); original = copy.deepcopy(catalog)
        catalog['files'][0]['name'] = '../escape'; self.rewrite(catalog)
        with self.assertRaisesRegex(BackupError, 'PATH_INVALID'):
            restore_host(self.root/'work/fixed', self.root/'work/restored', control=self.control)
        original['files'].append(copy.deepcopy(original['files'][0])); self.rewrite(original)
        with self.assertRaisesRegex(BackupError, 'DUPLICATE_PATH'):
            restore_host(self.root/'work/fixed', self.root/'work/restored', control=self.control)
        self.assertFalse((self.root/'work/restored').exists())
    def test_extra_file_refused(self):
        self.capture(); self.write(self.root/'work/fixed/files/host/extra', b'bad')
        with self.assertRaisesRegex(BackupError, 'UNDECLARED_FILE'):
            restore_host(self.root/'work/fixed', self.root/'work/restored', control=self.control)
    def test_existing_target_is_unchanged(self):
        self.capture(); (self.root/'work/restored').mkdir(mode=0o700)
        self.write(self.root/'work/restored/original', b'keep')
        with self.assertRaises(FileExistsError):
            restore_host(self.root/'work/fixed', self.root/'work/restored', control=self.control)
        self.assertEqual((self.root/'work/restored/original').read_bytes(), b'keep')
    def test_revocation_cleans_candidate(self):
        self.capture(); calls = 0
        def revoke():
            nonlocal calls
            calls += 1
            return calls < 4
        with self.assertRaisesRegex(BackupError, 'UNAUTHORIZED'):
            restore_host(self.root/'work/fixed', self.root/'work/restored', control=revoke)
        self.assertFalse((self.root/'work/restored').exists())
    def test_lost_maintenance_rejects_capture(self):
        with self.assertRaisesRegex(BackupError, 'UNAUTHORIZED'):
            capture_host(self.plan(), self.root/'work/fixed', control=self.control, maintenance=lambda: False)
        self.assertFalse((self.root/'work/fixed').exists())
    def test_multisegment_and_empty_file_roundtrip(self):
        self.write(self.root/'data/forward/empty', b'')
        with patch('instance_host.SEGMENT_BYTES', 4): catalog, _ = self.capture()
        self.assertTrue(any(len(f['segments']) > 1 for f in catalog['files']))
        restore_host(self.root/'work/fixed', self.root/'work/restored', control=self.control)
        self.assertEqual((self.root/'work/restored/forward-state/empty').read_bytes(), b'')

if __name__ == '__main__': unittest.main()
