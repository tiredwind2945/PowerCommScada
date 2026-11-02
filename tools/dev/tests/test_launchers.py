import importlib.util
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

DIRECTORY = Path(__file__).resolve().parents[1]
SPEC = importlib.util.spec_from_file_location('development_launcher', DIRECTORY / 'start-local.py')
launcher = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(launcher)


class LauncherTests(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        scripts = self.root / 'tools/dev'
        scripts.mkdir(parents=True)
        for name in ('start-server.sh', 'start-local.py', 'start-forward.sh'):
            shutil.copy2(DIRECTORY / name, scripts / name)
        self.script = scripts / 'start-server.sh'
        self.env = {key: value for key, value in os.environ.items()
                    if not key.startswith('POWERCOMM')}
        self.server = self.root / 'server'
        self.server.write_text('#!/bin/sh\nprintf "%s\\n" "$@"\n')
        self.server.chmod(0o755)
        self.env['POWERCOMMSCADA_SERVER_BIN'] = str(self.server)

    def run_shell(self, *args):
        return subprocess.run([str(self.script), *args], cwd='/tmp', env=self.env,
                              capture_output=True, text=True)

    def test_help_and_version_do_not_load_local_secrets_or_prepare(self):
        local = self.root / 'config/local'
        local.mkdir(parents=True)
        marker = self.root / 'unexpected-source'
        (local / 'server.env').write_text(f'touch "{marker}"\n')
        for flag in ('--help', '--version'):
            result = self.run_shell(flag)
            self.assertEqual(result.returncode, 0, result.stderr)
        self.assertFalse(marker.exists())
        self.assertFalse((local / '.auto-managed').exists())
        self.assertFalse((self.root / 'data').exists())

    def test_plain_start_requires_preparation_without_creating_configuration(self):
        result = self.run_shell()
        self.assertEqual(result.returncode, 2)
        self.assertIn('--prepare-local', result.stderr)
        self.assertFalse((self.root / 'config').exists())

    def test_prepare_rejects_custom_configuration(self):
        config = self.root / 'custom.json'
        config.write_text('{}')
        self.env['POWERCOMMSCADA_CONFIG'] = str(config)
        result = self.run_shell('--prepare-local')
        self.assertEqual(result.returncode, 2)
        self.assertEqual(config.read_text(), '{}')

    def test_existing_custom_start_keeps_server_arguments(self):
        config = self.root / 'custom.json'
        config.write_text('{}')
        self.env['POWERCOMMSCADA_CONFIG'] = str(config)
        result = self.run_shell('--existing-option')
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn(str(config), result.stdout)
        self.assertIn('--existing-option', result.stdout)
        self.assertFalse((self.root / 'data').exists())

    def test_legacy_configuration_is_not_silently_replaced(self):
        legacy = self.root / 'install/server.json'
        legacy.parent.mkdir()
        legacy.write_text('{}')
        result = self.run_shell()
        self.assertEqual(result.returncode, 2)
        self.assertIn('POWERCOMMSCADA_CONFIG', result.stderr)
        self.assertEqual(legacy.read_text(), '{}')

    def test_direct_python_help_cannot_provision(self):
        with patch.object(sys, 'argv', ['start-local.py', str(self.server), '--help']), \
                patch.object(launcher, 'ensure_local_configuration', side_effect=AssertionError('provision')), \
                patch.object(launcher.os, 'execve', side_effect=SystemExit(0)) as execute:
            with self.assertRaises(SystemExit):
                launcher.main()
            self.assertEqual(execute.call_args.args[1], [str(self.server), '--help'])

    def test_explicit_preparation_does_not_start_services(self):
        marker = self.root / '.auto-managed'
        marker.write_text('managed')
        with patch.object(sys, 'argv', ['start-local.py', str(self.server), '--prepare-only']), \
                patch.object(launcher, 'MARKER', marker), \
                patch.object(launcher, 'ensure_local_configuration', return_value=('fixture', 'fixture')), \
                patch.object(launcher, 'ensure_database_account') as provision, \
                patch.object(launcher, 'migration_binary', return_value=self.server), \
                patch.object(launcher, 'apply_migrations') as migrate, \
                patch.object(launcher, 'supervise', side_effect=AssertionError('started')):
            self.assertEqual(launcher.main(), 0)
            provision.assert_called_once()
            migrate.assert_called_once()

    def test_prepared_start_never_runs_database_preparation_or_migrations(self):
        marker = self.root / 'managed'
        marker.write_text('{}')
        with patch.object(sys, 'argv', ['start-local.py', str(self.server)]), \
                patch.object(launcher, 'MARKER', marker), patch.object(launcher, 'PROVISIONED', marker), \
                patch.object(launcher, 'CONFIG_FILE', marker), patch.object(launcher, 'ENV_FILE', marker), \
                patch.dict(os.environ, {'POWERCOMMSCADA_MYSQL_PASSWORD': 'fixture', 'POWERCOMMSCADA_IDENTITY_PEPPER_V1': 'fixture'}), \
                patch.object(launcher, 'ensure_local_configuration', side_effect=AssertionError('prepared')), \
                patch.object(launcher, 'apply_migrations', side_effect=AssertionError('migrated')), \
                patch.object(launcher, 'lan_address', return_value='192.168.1.2'), \
                patch.object(launcher, 'add_lan_origin'), patch.object(launcher, 'supervise', return_value=0) as start:
            self.assertEqual(launcher.main(), 0)
            start.assert_called_once()

    def test_forward_regression_entry_has_no_retired_web_root(self):
        self.env['POWERCOMM_FORWARD_EXECUTABLE'] = str(self.server)
        result = subprocess.run([str(self.script.parent / 'start-forward.sh')], cwd='/tmp',
                                env=self.env, capture_output=True, text=True)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertNotIn('--web-root', result.stdout)
        self.assertIn(str(self.root / 'data/forward'), result.stdout)


if __name__ == '__main__':
    unittest.main()
