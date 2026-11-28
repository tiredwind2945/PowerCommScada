import json
import os
from pathlib import Path
import shutil
import socket
import sqlite3
import subprocess
import tempfile
import unittest
from unittest.mock import patch

from fixtures import PRODUCT, make_package, update_manifest
import deploy
import installer
import managed_mysql
import runtime
import pdf_runtime
import pdf_permissions


class InstallerTests(unittest.TestCase):
    def setUp(self):
        permissions = patch.object(pdf_permissions, 'prepare')
        permissions.start()
        self.addCleanup(permissions.stop)
        self.temporary = tempfile.TemporaryDirectory(prefix='pc-installer-tests-')
        self.addCleanup(self.temporary.cleanup)
        self.base = Path(self.temporary.name)
        self.root = self.base / 'instance'
        self.package = self.base / 'package'
        manifest = make_package(self.package)
        for name in ('installer.py', 'managed_mysql.py', 'prepare_mysql.py', 'database_permissions.py'):
            relative = 'share/powercomm/product/' + name
            target = self.package / relative
            target.write_bytes((PRODUCT / name).read_bytes())
            target.chmod(0o644)
            manifest['files'][relative] = {'components':['Scada']}
        target = self.package / 'install/bin/install.py'
        target.parent.mkdir(parents=True)
        target.write_bytes((PRODUCT.parents[1] / 'install/bin/install.py').read_bytes())
        target.chmod(0o755)
        manifest['files']['install/bin/install.py'] = {'components':['Scada']}
        (self.package / 'manifest.json').write_text(json.dumps(manifest))
        for directory in self.package.rglob('*'):
            if directory.is_dir(): directory.chmod(0o755)
        update_manifest(self.package)

    def test_all_businesses_have_fixed_installation_and_no_unconfigured_choice(self):
        for business in installer.BUSINESSES:
            plan = deploy.instance_plan(business, self.root, 18081)
            self.assertEqual((plan['schemaVersion'], plan['scenario'], plan['entryPort']), (5,business,18081))
            record = {'schemaVersion':5,'scenario':business,'entryPort':18081,'prefix':str(self.root/'install'),
                      'dataDir':str(self.root/'data'),'configRefs':{'scada':'/unused','scadaSecrets':'/unused','forward':'/unused'}}
            arguments = runtime.instance_arguments(record, initializing=True)
            self.assertEqual(arguments[arguments.index('--business')+1], business)
            self.assertEqual(arguments[arguments.index('--port')+1], '18081')
        for business, port in (('unconfigured',18081),('forward',0),('forward',True)):
            with self.assertRaises(ValueError):
                deploy.instance_plan(business,self.root,port)

    def test_invalid_package_does_not_stop_or_delete_existing_instance(self):
        self.root.mkdir()
        sentinel = self.root / 'project'
        sentinel.write_text('keep until verification succeeds')
        (self.package / 'bin/powercommscada-server').write_text('corrupt')
        with patch.object(installer,'erase_instance') as erase:
            with self.assertRaises(ValueError):
                installer.install(self.package,self.root,'forward',18081,'process')
            erase.assert_not_called()
        self.assertTrue(sentinel.exists())

    def test_explicit_reinstall_removes_all_data_and_unlinks_external_symlink(self):
        self.root.mkdir()
        for name in ('program','project','database','credentials','unknown-legacy-file'):
            (self.root / name).write_text('old data')
        other = self.base / 'shared-database'
        other.mkdir()
        (other/'preserved').write_text('other instance')
        (self.root/'linked').symlink_to(other,target_is_directory=True)
        installer.erase_instance(self.root)
        self.assertFalse(self.root.exists())
        self.assertEqual((other/'preserved').read_text(),'other instance')

    def test_busy_instance_aborts_before_removing_files(self):
        self.root.mkdir()
        (self.root/'preserved').write_text('data')
        with patch.object(installer,'stop_instance',side_effect=RuntimeError('still running')):
            with self.assertRaises(RuntimeError):
                installer.erase_instance(self.root)
        self.assertTrue((self.root/'preserved').exists())

    def test_port_owned_by_another_listener_preserves_old_files(self):
        self.root.mkdir()
        (self.root/'preserved').write_text('data')
        with socket.socket() as listener:
            listener.setsockopt(socket.SOL_SOCKET,socket.SO_REUSEADDR,1)
            listener.bind(('127.0.0.1',0))
            listener.listen()
            with self.assertRaisesRegex(ValueError,'端口'):
                installer.erase_instance(self.root,port=listener.getsockname()[1])
        self.assertTrue((self.root/'preserved').exists())

    def test_same_filesystem_bind_mount_is_outside_deletion_scope(self):
        installer.assert_no_mounts(self.root,'1 0 8:1 / / rw - ext4 /dev/root rw')
        for mount in (str(self.root),str(self.root)+'/mounted',str(self.root)+r'/mounted\040directory'):
            with self.assertRaisesRegex(ValueError,'挂载点'):
                installer.assert_no_mounts(self.root,f'2 1 8:1 /source {mount} rw - ext4 /dev/root rw')

    def test_deletion_scope_rejects_home_source_package_and_symlink(self):
        for root in (Path.home(), PRODUCT.parents[1], self.package, Path('/var/lib')):
            with self.assertRaises(ValueError):
                installer.installation_root(root,self.package)
        link = self.base / 'link'
        link.symlink_to(self.base,target_is_directory=True)
        with self.assertRaises(ValueError):
            installer.installation_root(link/'instance',self.package)

    def test_forward_preparation_never_inspects_mysql(self):
        record={'scenario':'forward'}
        with patch.object(installer,'read_identity',return_value=('new-id','1')), patch.object(managed_mysql,'ensure') as ensure:
            installer.prepare_storage(record,self.package)
            ensure.assert_not_called()

    def test_auxiliary_pdf_preflight_failure_preserves_old_service_directory(self):
        self.root.mkdir()
        sentinel = self.root / 'project'
        sentinel.write_text('old project')
        with patch.object(managed_mysql, 'tools'), patch.object(installer.database_permissions, 'prepare'), \
             patch.object(pdf_runtime, 'prepare', side_effect=ValueError('PDF self-check failed')), \
             patch.object(installer, 'erase_instance') as erase:
            with self.assertRaisesRegex(ValueError, 'PDF self-check failed'):
                installer.install(self.package, self.root, 'auxiliary', 18081, 'process')
            erase.assert_not_called()
        self.assertEqual(sentinel.read_text(), 'old project')

    def test_forward_and_central_install_do_not_prepare_pdf(self):
        for business in ('forward', 'central'):
            with self.subTest(business=business), patch.object(managed_mysql, 'tools'), \
                 patch.object(installer.database_permissions, 'prepare'), \
                 patch.object(pdf_runtime, 'prepare') as prepare, \
                 patch.object(installer, 'erase_instance', side_effect=ValueError('stop before mutation')):
                with self.assertRaisesRegex(ValueError, 'stop before mutation'):
                    installer.install(self.package, self.root, business, 18081, 'process')
                prepare.assert_not_called()

    def test_user_service_pdf_preflight_failure_preserves_old_instance(self):
        self.root.mkdir()
        sentinel = self.root / 'project'; sentinel.write_text('old project')
        with patch.object(managed_mysql, 'tools'), patch.object(installer.database_permissions, 'prepare'), \
             patch.object(pdf_runtime, 'prepare', return_value=self.base / 'environment'), \
             patch.object(installer, 'user_systemctl'), \
             patch.object(pdf_runtime, 'check_user_service_environment', side_effect=ValueError('service sandbox denied')), \
             patch.object(installer, 'erase_instance') as erase:
            with self.assertRaisesRegex(ValueError, 'service sandbox denied'):
                installer.install(self.package, self.root, 'auxiliary', 18081, 'user')
        erase.assert_not_called()
        self.assertEqual(sentinel.read_text(), 'old project')

    def test_auxiliary_configures_pdf_before_native_initialization(self):
        events = []
        plan = deploy.instance_plan('auxiliary', self.root, 18081)
        with patch.object(pdf_runtime, 'prepare', return_value=self.base / 'prepared'), \
             patch.object(pdf_runtime, 'configure', side_effect=lambda *a, **k: events.append('pdf')), \
             patch.object(deploy, 'provision_local_node'), \
             patch.object(deploy.subprocess, 'run', side_effect=lambda *a, **k: events.append('native')):
            deploy.install_package(self.package, plan, check_runtime=False)
        self.assertEqual(events, ['pdf', 'native'])

    def test_fixed_instances_refuse_the_old_mysql_recovery_workflow(self):
        from instance_backup import BackupError
        from instance_generation import resolve
        from instance_host import plan_deployment
        for action in (lambda:resolve({'schemaVersion':5}),
                       lambda:plan_deployment({'schemaVersion':5},control=lambda:True)):
            with self.assertRaisesRegex(BackupError,'OWN_BACKUP_AND_RECOVERY'):
                action()

    def test_runtime_verification_cannot_initialize_a_missing_database(self):
        directory = self.base / 'private'
        directory.mkdir(mode=0o700)
        config, secrets = directory/'config.json',directory/'secrets.env'
        for path, text in ((config,json.dumps({'instanceDatabase':{'mode':'managed-local'}})),(secrets,'')):
            path.write_text(text)
            path.chmod(0o600)
        with patch.object(managed_mysql,'selected'), patch.object(managed_mysql,'tools') as tools:
            with self.assertRaisesRegex(managed_mysql.ManagedDatabaseError,'not initialized'):
                managed_mysql.ensure(directory,'id','1',config,secrets,self.package,allow_initialize=False)
            tools.assert_not_called()
        self.assertFalse((directory/'mysql').exists())

    def test_selected_business_and_port_are_bound_before_runtime_start(self):
        plan = deploy.instance_plan('forward',self.root,18081)
        self.root.mkdir(mode=0o700)
        # This test checks the real Python installer/native invocation contract;
        # native HTTP/database behavior is covered by the disposable package trial.
        with patch.object(deploy.subprocess,'run') as run:
            deploy.install_package(self.package,plan,check_runtime=False)
        command = next(call.args[0] for call in run.call_args_list if '--initialize-only' in call.args[0])
        self.assertIn('--business',command)
        self.assertEqual(command[command.index('--business')+1],'forward')
        self.assertEqual(command[command.index('--port')+1],'18081')
        settings=json.loads((self.root/'config/scada/server.json').read_text())
        self.assertNotIn('identity',settings)
        self.assertEqual((self.root/'config/scada/secrets.env').read_text(),'')


if __name__ == '__main__':
    unittest.main()
