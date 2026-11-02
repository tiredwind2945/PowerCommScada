import importlib.util
import contextlib
import os
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

spec = importlib.util.spec_from_file_location('prepare_mysql', Path(__file__).parents[1] / 'prepare_mysql.py')
module = importlib.util.module_from_spec(spec)
spec.loader.exec_module(module)


class TestPrepareMysql(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        root = Path(self.temp.name)
        self.secret = root / 'secrets.env'
        self.secret.write_text(module.TEMPLATE)
        self.secret.chmod(0o600)
        self.journal = root / 'journal'
        self.release = root / 'current'
        (self.release / 'bin').mkdir(parents=True)
        (self.release / 'bin/powercommscada-migrate-mysql').touch()
        self.sockpath = root / 'mysql.sock'
        self.sockpath.touch()
        self.calls = []
        self.conflict = False
        self.fail_creation = False
        self.nonempty = False
        self.tcp_mismatch = False

    def run_command(self, args, **kwargs):
        self.calls.append((args, kwargs))
        class Result:
            returncode = 0
            stdout = ''
        result = Result()
        if 'input' not in kwargs:
            return result
        sql = kwargs['input']
        if 'SHOW GRANTS' in sql:
            result.stdout = "GRANT ALL PRIVILEGES ON *.* TO 'root'@'localhost' WITH GRANT OPTION"
        elif 'SELECT @@server_uuid' in sql:
            result.stdout = ('ffffffff-bbbb-cccc-dddd-eeeeeeeeeeee' if self.tcp_mismatch and '--protocol=TCP' in args
                             else 'aaaaaaaa-bbbb-cccc-dddd-eeeeeeeeeeee')
        elif 'SELECT @@port' in sql:
            result.stdout = '3306\t0\t1' if self.conflict else '3306\t0\t0'
        elif 'information_schema.schemata' in sql:
            result.stdout = '0\t0'
        elif 'information_schema.tables' in sql:
            result.stdout = '1\t0\t0' if self.nonempty else '0\t0\t0'
        elif 'CREATE USER' in sql and self.fail_creation:
            result.returncode = 1
        return result

    @contextlib.contextmanager
    def fake_session(self, **kwargs):
        def sql(statement):
            result = self.run_command(['persistent-session'], input=statement)
            if result.returncode:
                raise module.PreparationError('unknown')
            return result.stdout.strip()
        yield sql

    def prepare(self, **kwargs):
        with patch.object(module.subprocess, 'run', side_effect=self.run_command), patch.object(module, '_mysql_session', side_effect=self.fake_session):
            return module.prepare(secrets_file=self.secret, journal_file=self.journal,
                                  release_dir=self.release, mysql_socket=self.sockpath,
                                  expected_secrets_uid=kwargs.pop('expected_secrets_uid', os.geteuid()),
                                  authorized=kwargs.pop('authorized', True), **kwargs)

    def test_inspection_only_reads_and_creates_nothing(self):
        with patch.object(module, '_mysql_session', side_effect=self.fake_session):
            result = module.inspect_mysql(mysql_socket=self.sockpath)
        self.assertTrue(result['databaseAbsent'])
        self.assertTrue(result['accountAbsent'])
        self.assertFalse(self.journal.exists())
        self.assertEqual(self.secret.read_text(), module.TEMPLATE)
        self.assertTrue(all(k.get('input', '').startswith(('SELECT ', 'SHOW ')) for _, k in self.calls))

    def test_fresh_install_secrets_private_and_migration_after_empty_proof(self):
        result = self.prepare()
        self.assertEqual(result['stage'], 'migration-complete')
        self.assertEqual(self.secret.stat().st_mode & 0o777, 0o600)
        contents = self.secret.read_text()
        self.assertIn('POWERCOMMSCADA_MYSQL_PASSWORD=', contents)
        self.assertIn('POWERCOMMSCADA_IDENTITY_PEPPER_V1=', contents)
        journal = self.journal.read_text()
        self.assertLess(journal.index('new-database-confirmed-empty'), journal.index('migration-attempt'))
        self.assertNotIn(contents.split("'")[1], journal)
        for args, kwargs in self.calls:
            self.assertNotIn(contents.split("'")[1], str(args))
        self.assertEqual(self.calls[-1][0][-1], '--backup-confirmed')

    def test_existing_account_or_database_fails_before_mutation(self):
        self.conflict = True
        with self.assertRaises(module.PreparationError):
            self.prepare()
        self.assertFalse(self.journal.exists())
        self.assertEqual(self.secret.read_text(), module.TEMPLATE)
        self.assertEqual(len(self.calls), 2)

    def test_failure_does_not_retry_or_delete_and_retains_secrets(self):
        self.fail_creation = True
        with self.assertRaises(module.PreparationError):
            self.prepare()
        self.assertIn('create-user-attempt', self.journal.read_text())
        before = self.secret.read_text()
        with self.assertRaises(module.PreparationError):
            self.prepare()
        self.assertEqual(before, self.secret.read_text())
        self.assertFalse(any('DROP ' in k.get('input', '') for _, k in self.calls))

    def test_edited_template_fails_before_database_creation(self):
        self.secret.write_text('manual credential\n')
        with self.assertRaises(module.PreparationError):
            self.prepare()
        self.assertEqual(self.secret.read_text(), 'manual credential\n')
        self.assertFalse(any('CREATE ' in k.get('input', '') for _, k in self.calls))

    def test_nonempty_database_is_not_migrated(self):
        self.nonempty = True
        with self.assertRaises(module.PreparationError):
            self.prepare()
        self.assertFalse(any('input' not in k for _, k in self.calls))
        self.assertNotIn('migration-attempt', self.journal.read_text())

    def test_tcp_server_mismatch_blocks_migration(self):
        self.tcp_mismatch = True
        with self.assertRaises(module.PreparationError):
            self.prepare()
        self.assertFalse(any('input' not in k for _, k in self.calls))
        self.assertNotIn('migration-attempt', self.journal.read_text())

    def test_explicit_authorization_required(self):
        with self.assertRaises(module.PreparationError):
            self.prepare(authorized=False)
        self.assertEqual(self.calls, [])

    def test_mysql8_expanded_global_grants_require_full_privilege_set(self):
        full = ('GRANT SELECT, INSERT, UPDATE, DELETE, CREATE, DROP, RELOAD, SHUTDOWN, PROCESS, FILE, '
                'REFERENCES, INDEX, ALTER, SHOW DATABASES, SUPER, CREATE TEMPORARY TABLES, LOCK TABLES, '
                'EXECUTE, REPLICATION SLAVE, REPLICATION CLIENT, CREATE VIEW, SHOW VIEW, CREATE ROUTINE, '
                'ALTER ROUTINE, CREATE USER, EVENT, TRIGGER, CREATE TABLESPACE, CREATE ROLE, DROP ROLE '
                'ON *.* TO `root`@`localhost` WITH GRANT OPTION')
        def inspect(grant):
            def sql(statement):
                if statement.startswith('SHOW '): return grant
                if statement.startswith('SELECT @@port'): return '3306\t0\t0'
                return 'aaaaaaaa-bbbb-cccc-dddd-eeeeeeeeeeee'
            return module._inspect_session(sql, 3306)
        self.assertTrue(inspect(full)['accountAbsent'])
        with self.assertRaises(module.PreparationError):
            inspect(full.replace('CREATE USER, ', ''))
        with self.assertRaises(module.PreparationError):
            inspect(full.replace(' WITH GRANT OPTION', ''))

    def test_template_requires_exact_owner_and_single_link(self):
        with self.assertRaises(module.PreparationError):
            self.prepare(expected_secrets_uid=os.geteuid() + 1)
        self.assertFalse(any('CREATE ' in k.get('input', '') for _, k in self.calls))
        self.journal.unlink()
        hardlink = self.secret.parent / 'alias'
        os.link(self.secret, hardlink)
        with self.assertRaises(module.PreparationError):
            self.prepare()
        self.assertFalse(any('CREATE ' in k.get('input', '') for _, k in self.calls))

    def test_path_rejects_untrusted_ancestor_owner_even_if_not_writable(self):
        defaults = self.secret.parent / 'client.cnf'
        defaults.write_text('[client]\nuser=root\n')
        defaults.chmod(0o600)
        original_lstat = Path.lstat
        ancestor = self.secret.parent
        def spoof(path):
            info = original_lstat(path)
            if path == ancestor:
                values = list(info)
                values[4] = os.geteuid() + 100
                return os.stat_result(values)
            return info
        with patch.object(Path, 'lstat', spoof), self.assertRaises(module.PreparationError):
            module._open_defaults(defaults)

    def test_defaults_rejects_symlink_and_noncredential_options(self):
        defaults = self.secret.parent / 'client.cnf'
        defaults.write_text('[client]\nuser=root\ninit-command=DROP DATABASE test\n')
        defaults.chmod(0o600)
        with self.assertRaises(module.PreparationError): module._open_defaults(defaults)
        defaults.write_text('[client]\nuser=root\npassword=secret\n')
        fd = module._open_defaults(defaults)
        os.close(fd)
        link = self.secret.parent / 'link'
        link.symlink_to(defaults)
        with self.assertRaises(module.PreparationError): module._open_defaults(link)

    def test_journal_symlink_is_not_followed(self):
        self.journal.symlink_to(self.secret)
        with self.assertRaises(OSError): module._record(self.journal, 'bad')
        self.assertEqual(self.secret.read_text(), module.TEMPLATE)

    def test_mysql_stream_boundaries_and_timeout(self):
        script = self.secret.parent / 'fake-mysql'
        script.write_text("#!/usr/bin/python3\nimport sys, re, time\nfor line in sys.stdin:\n if line.startswith('WAIT'): time.sleep(2)\n elif line.startswith('SELECT '):\n  m=re.fullmatch(r\"SELECT '(POWERCOMM_END_[0-9a-f]+)';\\n\",line)\n  print(m.group(1) if m else 'result',flush=True)\n")
        script.chmod(0o700)
        with module._MysqlSession([str(script)], timeout=1) as session:
            self.assertEqual(session('SELECT 1;'), 'result')
            self.assertEqual(session('SELECT 2;'), 'result')
        with self.assertRaises(module.PreparationError):
            with module._MysqlSession([str(script)], timeout=0.05) as session:
                session('WAIT;')


if __name__ == '__main__':
    unittest.main()
