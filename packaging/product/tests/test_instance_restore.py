from pathlib import Path
import hashlib
import io
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from test_instance_generation import fixture, pending
from instance_backup import BackupError, Source, _write_archive
from instance_generation import directory, resolve, target_binding
from instance_host import HostPlan, capture_host
from instance_restore import preflight, commit_restore, rollback_restore, stopped_for_rollback, resume_after_interruption, reconcile_restore
from instance_tasks import TaskStore, atomic
import runtime


class FrozenCliScope(unittest.TestCase):
    def test_help_states_limits_without_loading_a_deployment(self):
        import instance_maintenance
        import instance_restore
        for module, expected in (
            (instance_restore, ('pending_activation', 'identity only', 'Do not edit')),
            (instance_maintenance, ('Linux user-mode MySQL', 'interrupts business', 'does not prove')),
        ):
            with self.subTest(module=module.__name__), \
                    patch('sys.argv', [module.__name__+'.py', '--help']), \
                    patch('runtime.load_deployment') as load, \
                    patch('sys.stdout', new_callable=io.StringIO) as output:
                with self.assertRaises(SystemExit) as result:
                    module.main()
                self.assertEqual(result.exception.code, 0)
                text=' '.join(output.getvalue().split())
                for phrase in expected:self.assertIn(phrase, text)
                load.assert_not_called()

    def test_activation_is_not_a_cli_operation(self):
        import instance_restore
        for operation in ('activate', 'enable'):
            with self.subTest(operation=operation), \
                    patch('sys.argv', ['instance_restore.py', operation,
                        '--deployment', '/unused/deployment.json', '--directory', '/unused/work',
                        '--request-id', 'restore-1']), \
                    patch('runtime.load_deployment') as load, \
                    patch('sys.stderr', new_callable=io.StringIO):
                with self.assertRaises(SystemExit) as result:
                    instance_restore.main()
                self.assertEqual(result.exception.code, 2)
                load.assert_not_called()


class Restore(unittest.TestCase):
    def setUp(self):
        self.temp=tempfile.TemporaryDirectory();self.addCleanup(self.temp.cleanup)
        self.root=Path(self.temp.name);self.record=fixture(self.root)
        self.work=self.root/'work';self.work.mkdir(mode=0o700)
        self.allowed=lambda:True
        native=patch('instance_restore.native',return_value={'status':'verified'});native.start();self.addCleanup(native.stop)
        self.native=native

    def package(self, business='auxiliary'):
        root=self.root/'source';root.mkdir(mode=0o700)
        captured=self.root/'captured'
        from instance_backup import encode
        plan=HostPlan({}, {'password-peppers':encode({'schemaVersion':1,'values':{'stable':'pepper','identity.password.pepper.v1':'default-pepper'}})}, {}, {}, {})
        _,sources=capture_host(plan,captured,control=self.allowed,maintenance=self.allowed)
        catalog={'sourceSchemaVersion':63,'snapshot':{'sourceDeploymentId':'source-instance',
            'sourceIdentityDomainId':'source-domain','boundaryUtc':'2026-11-19T01:00:00.000Z','externalSecretRefs':['stable']},
            'participants':[{'id':'project.revisions','recordCount':'1','sha256':'a'*64}]}
        atomic(root/'catalog.json',catalog);atomic(root/'restore-info.json',{'schemaVersion':1})
        sources += [Source(root/'catalog.json','records/catalog.json','metadata'),Source(root/'restore-info.json','restore-info.json','metadata')]
        output=self.root/'source.zip'
        _write_archive(output,{'business':business,'database':'mysql','sourceSchemaVersion':63,'producerVersion':'0.1.0',
            'sourceInstanceId':'source-instance','snapshotTimeUtc':'2026-11-19T01:00:00.000Z','coverage':'host_instance'},sources,control=self.allowed)
        return output

    def test_preflight_fixes_input_and_does_not_stop_business(self):
        package=self.package()
        with patch('instance_restore.StoppedDeployment') as stopped:
            result=preflight(self.record,self.root,self.work,'restore-1',package,control=self.allowed)
            self.assertEqual(result['phase'],'preflight_complete',result)
            stopped.assert_not_called()
        self.assertEqual((self.work/'restore-1/input.zip').read_bytes(),package.read_bytes())
        self.assertFalse(directory(self.record).exists())
        self.assertEqual(preflight(self.record,self.root,self.work,'restore-1',package,control=self.allowed),result)

    def test_different_business_rejected_without_stopping(self):
        result=preflight(self.record,self.root,self.work,'restore-1',self.package('central'),control=self.allowed)
        self.assertEqual(result['blockers'],['RECOVERY_BUSINESS_MISMATCH'])
        self.assertFalse(directory(self.record).exists())

    def test_commit_requires_original_preflight_digest_version_and_target(self):
        result=preflight(self.record,self.root,self.work,'restore-1',self.package(),control=self.allowed)
        arguments=dict(provisioner_username='provisioner',provisioner_password='secret',identity_domain='target',control=self.allowed)
        with patch('instance_restore.StoppedDeployment') as stopped:
            for version,sha in ((0,result['result']['preflightSha256']),(result['version'],'0'*64)):
                with self.assertRaisesRegex(BackupError,'PREFLIGHT_VERSION_CONFLICT'):
                    commit_restore(self.record,self.root,self.work,'restore-1',version,sha,**arguments)
            with Path(self.record['configRefs']['scadaSecrets']).open('a') as stream:stream.write('POWERCOMM_CHANGED=1\n')
            with self.assertRaisesRegex(BackupError,'TARGET_CHANGED'):
                commit_restore(self.record,self.root,self.work,'restore-1',result['version'],result['result']['preflightSha256'],**arguments)
            stopped.assert_not_called()

    def test_changed_fixed_package_rejected_before_stop(self):
        result=preflight(self.record,self.root,self.work,'restore-1',self.package(),control=self.allowed)
        with (self.work/'restore-1/input.zip').open('ab') as stream:stream.write(b'changed')
        with patch('instance_restore.StoppedDeployment') as stopped:
            failed=commit_restore(self.record,self.root,self.work,'restore-1',result['version'],result['result']['preflightSha256'],
                provisioner_username='p',provisioner_password='s',identity_domain='d',control=self.allowed)
            self.assertEqual(failed['blockers'],['RECOVERY_PACKAGE_CHANGED']);stopped.assert_not_called()
            again=commit_restore(self.record,self.root,self.work,'restore-1',result['version'],result['result']['preflightSha256'],
                provisioner_username='p',provisioner_password='s',identity_domain='d',control=self.allowed)
            self.assertEqual(again,failed)

    def test_corrupt_package_fails_preflight(self):
        path=self.root/'broken.zip';path.write_bytes(b'broken')
        value=preflight(self.record,self.root,self.work,'restore-1',path,control=self.allowed)
        self.assertEqual(value['phase'],'failed');self.assertFalse(directory(self.record).exists())

    def pending_task(self):
        state=pending(self.record)
        (self.work/'restore-1').mkdir(mode=0o700)
        store=TaskStore(self.work)
        store.create('restore-1','restore',{'deploymentSha256':hashlib.sha256(__import__('instance_backup').encode(self.record)).hexdigest()},control=self.allowed)
        for phase in ('preflight','preflight_complete','freezing','installing','verifying','switching','pending_activation'):
            task=store.read('restore-1',control=self.allowed);store.advance('restore-1',task['version'],phase,control=self.allowed)
        root=Path(self.record['dataDir']);(root/'.maintenance').mkdir(mode=0o700);(root/'.runtime').mkdir(mode=0o700)
        atomic(root/'.runtime/runtime-state.json',{'schemaVersion':1,'processes':{}})
        atomic(root/'.maintenance/active.json',{'schemaVersion':1,'requestId':'restore-1','packageId':'trial','phase':'stopped','processes':{}})
        return state

    def test_restart_after_switch_can_rollback_without_repeating_install(self):
        state=self.pending_task()
        with patch('runtime.start',return_value={'components':{'Scada':{'processReady':True}}}) as start:
            result=rollback_restore(self.record,self.root,self.work,'restore-1',state['version'],control=self.allowed)
            self.assertEqual(result['status'],'original_restarted')
            self.assertEqual(rollback_restore(self.record,self.root,self.work,'restore-1',state['version'],control=self.allowed),result)
            self.assertEqual(start.call_count,1)
        self.assertEqual(resolve(self.record),self.record)
        self.assertTrue((directory(self.record)/'restored-1').exists())

    def test_rollback_rejects_changed_version_without_claim(self):
        self.pending_task()
        with self.assertRaisesRegex(BackupError,'VERSION_CONFLICT'):
            rollback_restore(self.record,self.root,self.work,'restore-1',2,control=self.allowed)
        self.assertFalse((self.work/'restore-1/rollback.json').exists())

    def test_recover_after_switch_starts_review_once_and_never_installs(self):
        state=self.pending_task()
        with patch('runtime.start',return_value={'components':{'Scada':{'processReady':True}}}) as start:
            value=resume_after_interruption(self.record,self.root,self.work,'restore-1',state['version'],review=True,control=self.allowed)
            self.assertEqual(value['status'],'review_started')
            self.assertEqual(resume_after_interruption(self.record,self.root,self.work,'restore-1',state['version'],review=True,control=self.allowed),value)
            self.assertEqual(start.call_count,1)
        self.assertEqual(resolve(self.record)['components'],['Scada'])

    def test_restore_authority_is_independent_of_source_account(self):
        state=self.pending_task()
        with self.assertRaisesRegex(BackupError,'UNAUTHORIZED'):
            resume_after_interruption(self.record,self.root,self.work,'restore-1',state['version'],review=True,control=lambda:False)
        self.assertTrue((Path(self.record['dataDir'])/'.maintenance/active.json').exists())

    def test_repeat_commit_still_requires_the_original_deployment(self):
        self.pending_task()
        other={**self.record,'productVersion':'different-target'}
        with patch('instance_restore.StoppedDeployment') as stopped:
            with self.assertRaisesRegex(BackupError,'TASK_INVALID'):
                commit_restore(other,self.root,self.work,'restore-1',1,'unused',
                    provisioner_username='p',provisioner_password='s',identity_domain='d',control=self.allowed)
            stopped.assert_not_called()

    def test_failed_install_can_resume_original_without_starting_candidate(self):
        from instance_generation import initialize_original
        state=initialize_original(self.record,identity_domain='target-domain',control=self.allowed,maintenance=self.allowed)
        (self.work/'restore-1').mkdir(mode=0o700)
        store=TaskStore(self.work)
        store.create('restore-1','restore',{'deploymentSha256':hashlib.sha256(__import__('instance_backup').encode(self.record)).hexdigest()},control=self.allowed)
        task=store.read('restore-1',control=self.allowed)
        store.advance('restore-1',task['version'],'failed',control=self.allowed,blockers=['TEST_INSTALL_FAILED'])
        with patch('runtime.start',return_value={'components':{'Scada':{'processReady':True},'Forward':{'processReady':True}}}) as start:
            value=resume_after_interruption(self.record,self.root,self.work,'restore-1',state['version'],review=False,control=self.allowed)
            self.assertEqual(value['status'],'original_restarted')
            self.assertEqual(start.call_count,1)
        self.assertEqual(resolve(self.record),self.record)

    def test_durable_switch_recovers_a_lost_task_update(self):
        self.pending_task()
        store=TaskStore(self.work);task=store.read('restore-1',control=self.allowed)
        task.update(phase='switching',result=None)
        atomic(self.work/'task-restore-1.json',task)
        value=reconcile_restore(self.record,self.work,'restore-1',control=self.allowed)
        self.assertEqual(value['phase'],'pending_activation')
        self.assertTrue(value['result']['dataRestored'])
        self.assertEqual(reconcile_restore(self.record,self.work,'restore-1',control=self.allowed),value)

    def test_failure_before_storage_initialization_can_resume_verified_original(self):
        (self.work/'restore-1').mkdir(mode=0o700)
        store=TaskStore(self.work)
        task=store.create('restore-1','restore',{'deploymentSha256':hashlib.sha256(__import__('instance_backup').encode(self.record)).hexdigest(),
            'targetSha256':target_binding(self.record)},control=self.allowed)
        store.advance('restore-1',task['version'],'failed',control=self.allowed,blockers=['TEST_DRAIN_FAILED'])
        with patch('runtime.start',return_value={'components':{}}):
            result=resume_after_interruption(self.record,self.root,self.work,'restore-1',0,review=False,control=self.allowed)
        self.assertEqual(result['status'],'original_restarted')
        self.assertFalse(directory(self.record).exists())

    def test_incomplete_storage_initialization_does_not_hide_original_task(self):
        import instance_restore
        TaskStore(self.work).create('restore-1','restore',{'deploymentSha256':hashlib.sha256(__import__('instance_backup').encode(self.record)).hexdigest()},control=self.allowed)
        directory(self.record).mkdir(mode=0o700)
        with patch('runtime.load_deployment',return_value=(self.record,self.root,None)), \
                patch('sys.argv',['instance_restore.py','query','--deployment',str(self.root/'deployment.json'),
                                  '--directory',str(self.work),'--request-id','restore-1']), patch('builtins.print') as output:
            self.assertEqual(instance_restore.main(),0)
        value=__import__('json').loads(output.call_args.args[0])
        self.assertEqual(value['task']['id'],'restore-1')
        self.assertEqual(value['storage']['phase'],'reconciliation_required')

    def test_crashed_task_fence_must_match_the_original_processes(self):
        self.pending_task()
        atomic(Path(self.record['dataDir'])/'.runtime/runtime-state.json',{'schemaVersion':1,'processes':{
            'Scada':{'pid':123,'startTicks':'456','packageId':'trial','ready':True}}})
        with self.assertRaisesRegex(BackupError,'PROCESS_NOT_STOPPED'):
            with stopped_for_rollback(self.record,'restore-1',self.allowed):pass


if __name__=='__main__':unittest.main()
