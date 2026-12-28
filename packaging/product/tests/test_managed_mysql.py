import hashlib
import json
from pathlib import Path
import sqlite3
import tempfile
import unittest
from unittest.mock import patch
import fixtures  # Adds the product tool directory used by these local tests.
import managed_mysql
import prepare_mysql


class ManagedMysqlTests(unittest.TestCase):
    def setUp(self):
        self.temp=tempfile.TemporaryDirectory();self.addCleanup(self.temp.cleanup)
        self.root=Path(self.temp.name);self.directory=self.root/'instance';self.directory.mkdir(mode=0o700)
        self.config=self.root/'platform.json';self.credentials=self.root/'platform.env'
        self.config.write_text(json.dumps({'instanceDatabase':{'mode':'managed-local'},'identity':{'mysql':{}}}));self.config.chmod(0o600)
        self.credentials.write_text(prepare_mysql.TEMPLATE);self.credentials.chmod(0o600)
        settings={'scadaConfig':str(self.config),'scadaSecrets':str(self.credentials)}
        with sqlite3.connect(self.directory/'instance.sqlite') as db:
            db.execute('CREATE TABLE instance(id INTEGER,instance_id TEXT,business TEXT,version INTEGER,settings BLOB)')
            db.execute('INSERT INTO instance VALUES(1,?,?,?,?)',('instance-1','auxiliary',2,json.dumps(settings)))
            db.execute('PRAGMA user_version=2')
        (self.directory/'instance.sqlite').chmod(0o600)

    def ensure(self):return managed_mysql.ensure(self.directory,'instance-1','2',self.config,self.credentials,self.root/'release')

    def test_no_platform_choice_never_discovers_mysql_or_creates_state(self):
        for business in ('','forward'):
            with sqlite3.connect(self.directory/'instance.sqlite') as db:db.execute('UPDATE instance SET business=?',(business,))
            with patch.object(managed_mysql,'tools',side_effect=AssertionError('MySQL touched')):
                with self.assertRaises(managed_mysql.ManagedDatabaseError):self.ensure()
            self.assertFalse((self.directory/'mysql').exists());self.assertFalse((self.directory/'mysql-control').exists())

    def test_stale_choice_and_reference_change_are_rejected(self):
        with self.assertRaises(managed_mysql.ManagedDatabaseError):managed_mysql.selected(self.directory,'instance-1','1',self.config,self.credentials)
        with self.assertRaises(managed_mysql.ManagedDatabaseError):managed_mysql.selected(self.directory,'other-instance','2',self.config,self.credentials)
        with self.assertRaises(managed_mysql.ManagedDatabaseError):managed_mysql.selected(self.directory,'instance-1','2',self.root/'other.json',self.credentials)

    def test_failed_or_foreign_state_is_never_reinitialized(self):
        (self.directory/'mysql').mkdir(mode=0o700)
        with patch.object(managed_mysql,'tools',return_value={'mysql':'/usr/bin/mysql','mysqld':'/usr/sbin/mysqld'}):
            with self.assertRaisesRegex(managed_mysql.ManagedDatabaseError,'inspect original state'):self.ensure()
        self.assertTrue((self.directory/'mysql').is_dir())

    def test_existing_database_binding_is_checked_without_preparing_again(self):
        data=self.directory/'mysql';control=self.directory/'mysql-control';data.mkdir(mode=0o700);control.mkdir(mode=0o700)
        (data/'auto.cnf').touch();(data/'mysql.ibd').touch()
        identity={'host':'127.0.0.1','port':12345,'databaseName':'powercommscada','username':'powercommscada_app','passwordSecretRef':'env:POWERCOMMSCADA_MYSQL_PASSWORD'}
        config=json.loads(self.config.read_text());config['identity']['mysql']=identity;self.config.write_text(json.dumps(config))
        marker={'instanceId':'instance-1','port':12345,'secretsSha256':hashlib.sha256(self.credentials.read_bytes()).hexdigest()}
        (control/'ready.json').write_text(json.dumps(marker));(control/'ready.json').chmod(0o600)
        with patch.object(managed_mysql,'tools',side_effect=AssertionError('reinitialized')):self.assertEqual(self.ensure(),marker)
        self.credentials.write_text('changed')
        with self.assertRaisesRegex(managed_mysql.ManagedDatabaseError,'binding changed'):self.ensure()

    def test_bootstrap_has_no_tcp_listener_and_private_files_reject_symlinks(self):
        self.assertNotIn('LD_LIBRARY_PATH',managed_mysql.server_environment(self.directory))
        self.assertIn('--skip-networking',managed_mysql.server_arguments(self.directory,0,networking=False))
        self.assertIn('--max-allowed-packet=268435456',managed_mysql.server_arguments(self.directory,3306))
        alias=self.root/'alias';alias.symlink_to(self.credentials)
        with self.assertRaises(managed_mysql.ManagedDatabaseError):managed_mysql.private(alias)
