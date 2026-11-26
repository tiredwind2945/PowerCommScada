from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

from fixtures import PRODUCT
import database_permissions as permissions


class DatabasePermissionsTests(unittest.TestCase):
    def setUp(self):
        self.temp=tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.directory=Path(self.temp.name)
        self.profile=self.directory/'profile'
        self.local=self.directory/'local'
        self.enabled=self.directory/'enabled'
        self.enabled.write_text('Y\n')
        self.profile.write_text('#include <abstractions/user-tmp>\n#include <local/usr.sbin.mysqld>\n')
        self.root=self.directory/'instance'

    def test_rule_is_owner_only_and_exact_directory_without_glob_injection(self):
        value=permissions.rules(self.root)
        self.assertEqual(value,f'owner "{self.root}/data/scada/mysql/" r,\nowner "{self.root}/data/scada/mysql/**" rwk,\n')
        for root in (Path('/'),Path('/home/../other'),Path('/home/user/*'),Path('/home/user/"'),Path('/home/user/\n')):
            with self.assertRaises(ValueError):permissions.rules(root)

    def test_only_missing_policy_permissions_require_system_preparation(self):
        options={'profile':self.profile,'local':self.local,'enabled':self.enabled}
        self.assertFalse(permissions.required(self.root,**options)) # system user-tmp abstraction
        self.profile.write_text('#include <local/usr.sbin.mysqld>\n')
        self.assertTrue(permissions.required(self.root,**options))
        self.local.write_text('# existing rules\n'+permissions.rules(self.root))
        self.assertFalse(permissions.required(self.root,**options))
        self.enabled.write_text('N\n');self.local.unlink()
        self.assertFalse(permissions.required(self.root,**options))

    def test_privileged_helper_adds_only_instance_rules_without_stopping_mysql(self):
        with patch.object(permissions.os,'geteuid',return_value=0),patch.object(permissions.subprocess,'run') as run:
            permissions.grant(self.root,profile=self.profile,local=self.local)
        self.assertIn(permissions.rules(self.root),self.local.read_text())
        self.assertEqual(run.call_args.args[0],['/usr/sbin/apparmor_parser','-r','-T',str(self.profile)])

    def test_failed_policy_reload_restores_absent_local_configuration(self):
        with patch.object(permissions.os,'geteuid',return_value=0),patch.object(permissions.subprocess,'run',side_effect=OSError('reload failed')):
            with self.assertRaises(OSError):permissions.grant(self.root,profile=self.profile,local=self.local)
        self.assertFalse(self.local.exists())

    def test_noninteractive_permission_failure_happens_before_any_deletion(self):
        with patch.object(permissions,'required',return_value=True),patch.object(permissions.os,'geteuid',return_value=1000),patch.object(permissions.sys.stdin,'isatty',return_value=False),patch.object(permissions.subprocess,'run',side_effect=OSError('no privilege')) as run:
            with self.assertRaisesRegex(ValueError,'尚未清理旧实例'):
                permissions.prepare(self.root,PRODUCT/'database_permissions.py')
        self.assertEqual(run.call_args.args[0][:2],['sudo','-n'])


if __name__=='__main__':unittest.main()
