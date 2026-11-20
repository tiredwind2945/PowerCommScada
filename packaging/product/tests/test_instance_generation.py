from pathlib import Path
import hashlib
import sys
import tempfile
import unittest
from unittest.mock import patch, Mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import runtime
from instance_backup import BackupError, encode
from instance_generation import (directory, initialize_original, prepare_review_binding, resolve, target_binding)
from instance_storage import GenerationStore
from instance_tasks import atomic


def fixture(root, business='auxiliary'):
    for name in ('data', 'data/scada', 'data/forward', 'config', 'config/scada', 'config/forward'):
        (root/name).mkdir(mode=0o700)
    refs = {'scada': str(root/'config/scada/server.json'), 'scadaSecrets': str(root/'config/scada/secrets.env'),
            'forward': str(root/'config/forward/runtime.json')}
    record = {'mode': 'user', 'packageId': 'trial', 'productVersion': '0.1.0', 'schemaVersion': 2,
              'scenario': 'auxiliary', 'role': 'combined', 'services': {}, 'components': ['Scada', 'Forward'],
              'dataDir': str(root/'data'), 'configDir': str(root/'config'), 'configRefs': refs}
    config = {'schemaVersion': 1, 'http': {'listenAddress': '127.0.0.1', 'port': 12345},
              'identity': {'enabled': True, 'allowedOrigins': ['http://127.0.0.1:12345'],
                  'mysql': {'host': '127.0.0.1', 'port': 3306, 'databaseName': 'old_db', 'username': 'old_user',
                            'passwordSecretRef': 'env:POWERCOMM_OLD_DB'},
                  'passwordPepperSecretRefs': {'stable': 'env:POWERCOMM_PEPPER'}},
              'businessSelection': {'directory': str(root/'data/scada/business'), 'instanceId': 'target-instance'},
              'forwardIngress': {'enabled': False}, 'control': {'enabled': False}}
    (root/'data/scada/business').mkdir(mode=0o700)
    if business != 'unconfigured':config['businessPresentation'] = business
    atomic(Path(refs['scada']), config)
    Path(refs['scadaSecrets']).write_text('POWERCOMM_OLD_DB=target-password\nPOWERCOMM_PEPPER=old-pepper\n')
    Path(refs['scadaSecrets']).chmod(0o600)
    certificate = root/'config/test.pem';certificate.write_bytes(b'test-tls');certificate.chmod(0o600)
    atomic(Path(refs['forward']), {'schemaVersion': 1, 'mode': 'managed', 'nodeId': 'n', 'authorityId': 'a',
        'machineId': 'm', 'allowFirstActivation': True, 'scada': {'host': '127.0.0.1', 'port': 9443, 'peerName': 's',
            'caFile': str(certificate), 'certificateFile': str(certificate), 'privateKeyFile': str(certificate)}})
    return record


def pending(record, business='auxiliary'):
    allowed = lambda: True
    initialize_original(record, identity_domain='target-domain', control=allowed, maintenance=allowed)
    root = directory(record)/'restored-1';root.mkdir(mode=0o700)
    (root/'host').mkdir(mode=0o700);(root/'host/credentials').mkdir(mode=0o700)
    atomic(root/'host/credentials/password-peppers', {'schemaVersion': 1, 'values': {'stable': 'source-pepper'}})
    descriptor = prepare_review_binding(record, 'restored-1', 'restore-1', root/'host',
        {'business': business, 'sourceInstanceId': 'source-instance', 'identityDomainId': 'source-domain'},
        {'database': 'powercomm_restore_'+'a'*32, 'reviewUsername': 'pc_review_'+'b'*20}, 'c'*64, control=allowed)
    store = GenerationStore(directory(record))
    store.stage(descriptor, 1, 'restore-1', control=allowed, maintenance=allowed)
    return store.switch_verified(2, 'restore-1', descriptor['digest'], control=allowed, maintenance=allowed)


class Generations(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory();self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name);self.record = fixture(self.root)

    def test_pending_selects_one_complete_new_generation_and_only_identity(self):
        original = dict(self.record);state = pending(self.record)
        selected = resolve(self.record)
        self.assertEqual(selected['components'], ['Scada'])
        self.assertNotEqual(selected['dataDir'], original['dataDir'])
        config = runtime.configuration(selected, 'Scada')
        self.assertEqual(config['identity']['mysql']['databaseName'], state['active']['database']['binding'])
        self.assertEqual(config['http'], runtime.configuration(original, 'Scada')['http'])
        self.assertFalse(config['forwardIngress']['enabled'])
        self.assertFalse(config['identity']['bootstrapDefaultAdministrator'])
        values = runtime.secrets_environment(Path(selected['configRefs']['scadaSecrets']))
        self.assertIn('source-pepper', values.values())
        self.assertNotIn('target-password', values.values())
        self.assertEqual(self.record, original)

    def test_changed_configuration_or_credentials_cannot_start(self):
        pending(self.record);selected = resolve(self.record)
        for name in selected['configRefs'].values():
            path = Path(name);before = path.read_bytes()
            path.write_bytes(before+b' ')
            with self.assertRaisesRegex(BackupError, 'CONFIGURATION_CHANGED'):resolve(self.record)
            path.write_bytes(before)

    def test_descriptor_and_binding_must_agree(self):
        pending(self.record)
        binding = directory(self.record)/'restored-1.json'
        binding.write_bytes(binding.read_bytes()+b' ')
        with self.assertRaisesRegex(BackupError, 'DIGEST_MISMATCH'):resolve(self.record)

    def test_missing_initialization_does_not_fall_back_to_old_storage(self):
        directory(self.record).mkdir(mode=0o700)
        with self.assertRaises(BackupError):resolve(self.record)

    def test_activation_in_progress_does_not_start_business(self):
        pending(self.record)
        GenerationStore(directory(self.record)).claim_activation(3, 'activate-1', control=lambda:True, maintenance=lambda:True)
        with self.assertRaisesRegex(BackupError, 'RECONCILIATION'):resolve(self.record)

    def test_rollback_selects_entire_old_binding_and_retains_new(self):
        pending(self.record)
        state = GenerationStore(directory(self.record)).rollback(3, 'rollback-1', control=lambda:True, maintenance=lambda:True)
        self.assertEqual(resolve(self.record), self.record)
        self.assertEqual(state['rollback']['id'], 'restored-1')
        self.assertTrue((directory(self.record)/'restored-1/host/credentials/password-peppers').is_file())

    def test_blank_target_can_select_package_business(self):
        config = runtime.configuration(self.record, 'Scada');config.pop('businessPresentation')
        atomic(Path(self.record['configRefs']['scada']), config)
        atomic(self.root/'data/scada/business/state.json', {'schemaVersion':1,'instanceId':'target-instance',
            'business':'','version':'0','operations':[]})
        pending(self.record, 'central')
        self.assertEqual(runtime.configuration(resolve(self.record), 'Scada')['businessPresentation'], 'central')

    def test_target_binding_includes_business_selection_version(self):
        state=self.root/'data/scada/business/state.json'
        atomic(state,{'schemaVersion':1,'instanceId':'target-instance','business':'auxiliary','version':'1','operations':[]})
        before=target_binding(self.record)
        atomic(state,{'schemaVersion':1,'instanceId':'target-instance','business':'auxiliary','version':'2','operations':[]})
        self.assertNotEqual(target_binding(self.record),before)

    def test_rollback_never_starts_with_changed_original_tls_credentials(self):
        pending(self.record)
        (self.root/'config/test.pem').write_bytes(b'changed-certificate')
        GenerationStore(directory(self.record)).rollback(3,'rollback-1',control=lambda:True,maintenance=lambda:True)
        with self.assertRaisesRegex(BackupError,'CONFIGURATION_CHANGED'):
            resolve(self.record)

    def test_target_binding_changes_with_credentials_or_business(self):
        first = target_binding(self.record)
        with Path(self.record['configRefs']['scadaSecrets']).open('a') as stream:stream.write('POWERCOMM_NEXT=x\n')
        self.assertNotEqual(first, target_binding(self.record))

    def test_review_start_never_creates_forward_process(self):
        pending(self.record)
        child = Mock(pid=2147483000)
        with patch('runtime.subprocess.Popen', return_value=child) as launch, patch('runtime.wait_ready'), \
                patch('runtime.process_ticks', return_value='123'), patch('runtime.status', return_value={'done': True}):
            self.assertEqual(runtime.start(self.record, self.root/'release'), {'done': True})
        runtime._children.pop(child.pid, None)
        self.assertEqual(launch.call_count, 1)
        self.assertIn('powercomm-scada-launch', launch.call_args.args[0][0])
        state = runtime.load_state(Path(self.record['dataDir'])/'.runtime')
        self.assertEqual(set(state['processes']), {'Scada'})

    def test_review_health_cannot_be_confused_with_business_ready(self):
        pending(self.record);selected=resolve(self.record)
        valid={'service':'powercommscada-server','version':'0.1.0','status':'ok','runtimeMode':'recovery_review',
               'businessState':'pending_activation','generationId':'restored-1','activationEligible':False,
               'checks':[{'name':name,'status':'ok'} for name in ('recovery-identity','transport')]}
        with patch('runtime.http_json',return_value=valid):self.assertTrue(runtime.probe_http(selected,'Scada'))
        for change in ({'runtimeMode':'normal'},{'generationId':'old'},{'activationEligible':True},{'checks':[]}):
            with patch('runtime.http_json',return_value={**valid,**change}):self.assertFalse(runtime.probe_http(selected,'Scada'))


if __name__ == '__main__':unittest.main()
