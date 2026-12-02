import json
from pathlib import Path
import re
import sqlite3
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from instance_backup import BackupError
from instance_storage import LOCAL_FORWARD_MCP_SCHEMA_V1, LOCAL_FORWARD_SCHEMA_V2, restore_local_forward_sqlite

class SqliteInstallation(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.root = Path(self.temp.name)
        self.source = self.root/'source.db'
        with sqlite3.connect(self.source) as db:
            for sql in LOCAL_FORWARD_SCHEMA_V2:
                db.execute(sql)
            db.execute('PRAGMA user_version=2')
            db.execute("INSERT INTO metadata VALUES(1,17,?)", ('a'*64,))
            db.execute('INSERT INTO channels VALUES(?,?)', ('channel-1', b'\x00\xff\x00\x80'))
            db.execute('INSERT INTO points VALUES(?,?,?)', ('point-1','channel-1',b'{"value":1}'))
            db.execute('INSERT INTO configuration_drafts(id,base_generation,sha256,data,state) VALUES(?,?,?,?,?)', ('draft-1',17,'b'*64,b'{"name":"draft"}','draft'))
            db.execute('INSERT INTO configuration_drafts(id,base_generation,sha256,data,state) VALUES(?,?,?,?,?)', ('old-publish',17,'c'*64,b'{}','publishing'))
            db.execute("UPDATE sqlite_sequence SET seq=1234 WHERE name='configuration_drafts'")
        db.close()
    def tearDown(self):
        self.temp.cleanup()
    def install(self, **kwargs):
        return restore_local_forward_sqlite(self.source, self.root/'candidate.db', control=lambda: True, **kwargs)
    def test_all_values_drafts_and_watermark(self):
        result = self.install()
        self.assertEqual(result['status'], 'candidate_verified')
        self.assertFalse(result['activationEligible'])
        with sqlite3.connect(self.root/'candidate.db') as db:
            self.assertEqual(db.execute('SELECT data FROM channels').fetchone()[0], b'\x00\xff\x00\x80')
            self.assertEqual(db.execute('SELECT state FROM configuration_drafts ORDER BY ordinal').fetchall(), [('draft',),('publishing',)])
            self.assertEqual(db.execute('SELECT seq FROM sqlite_sequence').fetchone()[0], 1234)
        db.close()
    def test_uploaded_trigger_and_unknown_table_never_execute(self):
        with sqlite3.connect(self.source) as db:
            db.execute('CREATE TABLE injected(value TEXT)')
            db.execute("CREATE TRIGGER malicious AFTER INSERT ON channels BEGIN INSERT INTO injected VALUES('executed'); END")
        db.close()
        with self.assertRaisesRegex(BackupError, 'SCHEMA_MISMATCH'):
            self.install()
        self.assertFalse((self.root/'candidate.db').exists())
    def test_missing_reference_fails_without_publishing(self):
        with sqlite3.connect(self.source) as db:
            db.execute("UPDATE points SET channel_id='absent'")
        db.close()
        with self.assertRaisesRegex(BackupError, 'FOREIGN_KEY_MISMATCH'):
            self.install()
        self.assertFalse((self.root/'candidate.db').exists())
    def test_refuse_live_wal_version_and_capacity(self):
        sidecar = Path(str(self.source)+'-wal'); sidecar.write_bytes(b'live')
        with self.assertRaisesRegex(BackupError, 'FIXED_SNAPSHOT_REQUIRED'):
            self.install()
        sidecar.unlink()
        with self.assertRaisesRegex(BackupError, 'CAPACITY'):
            self.install(maximum_bytes=100)
        with sqlite3.connect(self.source) as db:
            db.execute('PRAGMA user_version=3')
        db.close()
        with self.assertRaisesRegex(BackupError, 'VERSION_UNSUPPORTED'):
            self.install()
    def test_revocation_and_destination_preservation(self):
        with self.assertRaisesRegex(BackupError, 'UNAUTHORIZED'):
            restore_local_forward_sqlite(self.source, self.root/'candidate.db', control=lambda: False)
        target = self.root/'candidate.db'; target.write_bytes(b'old instance')
        with self.assertRaisesRegex(BackupError, 'DESTINATION_EXISTS'):
            self.install()
        self.assertEqual(target.read_bytes(), b'old instance')
    def test_mcp_audit_round_trip_does_not_reenable_grant(self):
        with sqlite3.connect(self.source) as db:
            for sql in LOCAL_FORWARD_MCP_SCHEMA_V1:
                db.execute(sql)
            db.execute("INSERT INTO mcp_grant VALUES(1,1,3,1,'local-admin')")
            db.execute("INSERT INTO mcp_audit VALUES(1,'2026-12-01','mcp.save-draft','local-admin',3,'draft-1',?)",
                       (b'{"state":"saved"}',))
        db.close()
        self.assertEqual(self.install()['status'], 'candidate_verified')
        with sqlite3.connect(self.root/'candidate.db') as db:
            self.assertEqual(db.execute('SELECT authz_version,enabled,actor FROM mcp_grant').fetchall(), [(4,0,'')])
            self.assertEqual(db.execute("SELECT receipt FROM mcp_audit WHERE job_id='draft-1'").fetchone()[0],
                             b'{"state":"saved"}')
        db.close()

    def test_schema_coverage_matches_native_adapter(self):
        root = Path(__file__).resolve().parents[3]
        source = (root/'server/forward/infrastructure/repositories/LocalForwardConfigStore.cpp').read_text()
        statements = re.findall(r'"(CREATE TABLE [^"\n]+)"', source)
        statements = tuple(sql.replace(' IF NOT EXISTS','') for sql in statements)
        self.assertEqual(statements, LOCAL_FORWARD_SCHEMA_V2 + LOCAL_FORWARD_MCP_SCHEMA_V1,
                         'New SQLite schema needs an explicit backup/restore adapter update')
        self.assertIn('PRAGMA user_version=2', source)

if __name__ == '__main__':
    unittest.main()
