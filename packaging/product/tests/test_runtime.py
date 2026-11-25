import json
import os
from pathlib import Path
import socket
import sqlite3
import tempfile
import unittest
from unittest.mock import patch

from fixtures import install_fixture
import deploy
import runtime


def unused_port():
    with socket.socket() as stream:
        stream.bind(('127.0.0.1',0))
        return stream.getsockname()[1]


class RuntimeTests(unittest.TestCase):
    def setUp(self):
        self.temporary=tempfile.TemporaryDirectory(prefix='pc-runtime-')
        self.addCleanup(self.temporary.cleanup)
        self.directory=Path(self.temporary.name)

    def test_scada_health_requires_identity_version_and_required_checks(self):
        valid={'service':'powercommscada-server','version':'0.1.0','status':'ok',
               'checks':[{'name':name,'status':'ok'} for name in ('module-lifecycle','transport')]}
        self.assertTrue(runtime.validate_scada_health(valid,'0.1.0',False))
        self.assertFalse(runtime.validate_scada_health(valid,'0.1.0',True))
        self.assertFalse(runtime.validate_scada_health(valid,'0.2.0',False))
        for change in ({'status':'failed'},{'service':'another-service'},
                       {'checks':[{'name':'transport','status':'ok'}]},
                       {'checks':[{'name':'module-lifecycle','status':'failed'},{'name':'transport','status':'ok'}]}):
            self.assertFalse(runtime.validate_scada_health({**valid,**change},'0.1.0',False))

    def test_sqlite_entry_start_ignores_mysql_config_and_secret_files(self):
        record,release=install_fixture(self.directory,'unconfigured','combined')
        with sqlite3.connect(Path(record['dataDir'])/'scada/instance.sqlite') as db:
            settings=json.loads(db.execute('SELECT settings FROM instance').fetchone()[0])
            settings.update(port=unused_port());settings['origin']='http://127.0.0.1:'+str(settings['port'])
            db.execute('UPDATE instance SET settings=?',(json.dumps(settings).encode(),))
        # Deliberately remove future platform inputs. Initial setup is wholly
        # independent of them; this fixture checks supervision, not business.
        Path(record['configRefs']['scada']).unlink()
        Path(record['configRefs']['scadaSecrets']).unlink()
        with (patch.object(runtime,'configuration',side_effect=AssertionError('platform configuration read')),
              patch.object(runtime,'secrets_environment',side_effect=AssertionError('platform secrets read'))):
            try:
                report=runtime.start(record,release,timeout=5)
                self.assertTrue(report['components']['Scada']['processReady'])
                self.assertEqual(set(report['components']),{'Scada'})
            finally:
                runtime.stop(record)

    def test_retained_business_incident_does_not_block_process_readiness(self):
        checks=[{'name':name,'status':'ok'} for name in ('module-lifecycle','transport','forward-ingress')]
        checks.append({'name':'calculation-history','status':'degraded','detail':'CALCULATED_PRODUCER_PREVIOUS_RUN_UNSEALED'})
        report={'service':'powercommscada-server','version':'0.1.0','status':'degraded','checks':checks}
        self.assertTrue(runtime.validate_scada_health(report,'0.1.0',True))
        for critical in ('module-lifecycle','transport','forward-ingress'):
            broken=json.loads(json.dumps(report))
            next(item for item in broken['checks'] if item['name']==critical)['status']='degraded'
            self.assertFalse(runtime.validate_scada_health(broken,'0.1.0',True))
        self.assertEqual(report['checks'][-1]['detail'],'CALCULATED_PRODUCER_PREVIOUS_RUN_UNSEALED')

    def test_bootstrap_does_not_require_an_inactive_business_listener(self):
        report={'service':'powercommscada-server','version':'0.1.0','status':'ok','business':'unconfigured',
                'checks':[{'name':name,'status':'ok'} for name in ('module-lifecycle','transport')]}
        self.assertTrue(runtime.validate_scada_health(report,'0.1.0',True))
        self.assertFalse(runtime.validate_scada_health(report,'0.1.0',True,'forward'))
        for business in ('forward','auxiliary','central','invalid'):
            self.assertFalse(runtime.validate_scada_health({**report,'business':business},'0.1.0',True))

    def test_secret_assignments_are_not_shell_commands_and_require_private_modes(self):
        secret=self.directory/'secrets.env'
        secret.write_text('POWERCOMMSCADA_MYSQL_PASSWORD="$(touch NEVER)"\n')
        secret.chmod(0o600)
        self.assertEqual(runtime.secrets_environment(secret)['POWERCOMMSCADA_MYSQL_PASSWORD'],'$(touch NEVER)')
        self.assertFalse((self.directory/'NEVER').exists())
        secret.chmod(0o644)
        with self.assertRaises(ValueError): runtime.secrets_environment(secret)
        secret.chmod(0o600); secret.write_text('LD_PRELOAD=malicious\n')
        with self.assertRaises(ValueError): runtime.secrets_environment(secret)

    def test_real_scada_process_start_status_stop_in_user_mode(self):
        record,release=install_fixture(self.directory)
        config=Path(record['configRefs']['scada'])
        credential=self.directory/'test-tls.pem'
        credential.write_text('test credential'); credential.chmod(0o600)
        config.write_text(json.dumps({'schemaVersion':1,'http':{'listenAddress':'127.0.0.1','port':unused_port()},
                                     'identity':{'enabled':False},'forwardIngress':{'enabled':True,
                                     'caCertificatePath':str(credential),'serverCertificatePath':str(credential),
                                     'serverPrivateKeyPath':str(credential)}}))
        try:
            report=runtime.start(record,release,timeout=5)
            self.assertTrue(report['components']['Scada']['processRunning'])
            self.assertTrue(report['components']['Scada']['processReady'])
            self.assertEqual(report['components']['Scada']['businessState'],'not-assessed')
            with self.assertRaises(ValueError): runtime.start(record,release,timeout=2)
        finally:
            report=runtime.stop(record)
        self.assertFalse(report['components']['Scada']['processRunning'])

    def test_real_combined_start_keeps_degraded_business_health_visible(self):
        record,release=install_fixture(self.directory,'forward','combined')
        scada=Path(record['configRefs']['scada']);config=json.loads(scada.read_text())
        config['http']['port']=unused_port();config['identity']['enabled']=False
        for key in ('caCertificatePath','serverCertificatePath','serverPrivateKeyPath'):
            path=self.directory/(key+'.pem');path.write_text('fixture credential');path.chmod(0o600);config['forwardIngress'][key]=str(path)
        scada.write_text(json.dumps(config))
        forward=json.loads(Path(record['configRefs']['forward']).read_text())
        for key in ('caFile','certificateFile','privateKeyFile'):
            path=Path(forward['scada'][key]);path.write_text('fixture credential');path.chmod(0o600)
        report={'service':'powercommscada-server','version':record['productVersion'],'status':'degraded',
                'checks':[{'name':name,'status':'ok'} for name in ('module-lifecycle','transport','forward-ingress')]+
                         [{'name':'calculation-history','status':'degraded','detail':'CALCULATED_PRODUCER_PREVIOUS_RUN_UNSEALED'}]}
        try:
            with patch.object(runtime,'http_json',return_value=report):
                result=runtime.start(record,release,timeout=5)
                self.assertTrue(result['components']['Scada']['processReady'])
                self.assertTrue(result['components']['Forward']['processReady'])
                self.assertEqual(result['components']['Scada']['businessState'],'not-assessed')
                self.assertEqual(report['status'],'degraded')
        finally:runtime.stop(record)

    def test_forward_combined_uses_managed_command_without_local_web(self):
        record,release=install_fixture(self.directory,'forward','combined')
        command,_=runtime.command_environment(record,release,'Forward')
        self.assertIn('--managed-node-id',command)
        self.assertIn('--allow-first-activation',command)
        self.assertNotIn('--web-root',command)
        self.assertNotIn('--management-token-file',command)

    def test_batch_switches_reach_packaged_process_without_general_env_inheritance(self):
        record,release=install_fixture(self.directory,'forward','combined')
        with patch.dict(os.environ, {'POWERCOMM_IEC104_BATCH_INPUT':'1',
                                    'POWERCOMM_IEC104_BATCH_OUTPUT':'0', 'LD_PRELOAD':'not-inherited'}, clear=True):
            _,env=runtime.command_environment(record,release,'Forward')
            self.assertEqual(env['POWERCOMM_IEC104_BATCH_INPUT'],'1')
            self.assertEqual(env['POWERCOMM_IEC104_BATCH_OUTPUT'],'0')
            self.assertNotIn('LD_PRELOAD',env)
        with patch.dict(os.environ, {'POWERCOMM_IEC104_BATCH_INPUT':'yes'}, clear=True):
            with self.assertRaises(ValueError):runtime.command_environment(record,release,'Forward')

    def test_real_managed_forward_reports_pending_activation_separately(self):
        record,release=install_fixture(self.directory,'central','node')
        path=Path(record['configRefs']['forward'])
        config=json.loads(path.read_text())
        for key in ('caFile','certificateFile','privateKeyFile'):
            credential=Path(config['scada'][key]); credential.write_text('test credential'); credential.chmod(0o600)
        with self.assertRaisesRegex(ValueError,'First managed activation'):
            runtime.command_environment(record,release,'Forward')
        config['allowFirstActivation']=True; path.write_text(json.dumps(config))
        try:
            report=runtime.start(record,release,timeout=5)
            self.assertTrue(report['components']['Forward']['processReady'])
            self.assertEqual(report['components']['Forward']['businessState'],'pending-first-activation')
        finally:
            runtime.stop(record)

    def test_interrupted_start_requires_explicit_stop(self):
        record,_=install_fixture(self.directory)
        directory=Path(record['dataDir'])/'.runtime'; directory.mkdir(mode=0o700)
        runtime.atomic_json(directory/'pending-start.json',{'schemaVersion':1,'packageId':record['packageId']})
        with self.assertRaisesRegex(ValueError,'Interrupted'):
            runtime.start(record,Path(record['prefix'])/'current',timeout=1)
        runtime.stop(record)
        self.assertFalse((directory/'pending-start.json').exists())

    def test_pid_reuse_never_counts_as_the_recorded_process(self):
        item={'pid':os.getpid(),'startTicks':'not-the-current-start','packageId':'fixture-1','ready':True}
        self.assertFalse(runtime.process_running(item,'fixture-1'))

    def test_systemd_can_read_public_reference_record_but_group_writes_are_rejected(self):
        record,_=install_fixture(self.directory)
        record['mode']='systemd'
        path=Path(record['prefix'])/'deployment.json'
        path.write_text(json.dumps(record)); path.chmod(0o644)
        # This fixture lives in /tmp; exercise record permissions independently
        # of the separate systemd path visibility policy.
        with patch.object(deploy,'systemd_directories'):
            loaded,_,_=runtime.load_deployment(path)
        self.assertEqual(loaded['mode'],'systemd')
        path.chmod(0o664)
        with self.assertRaisesRegex(ValueError,'permissions'):
            runtime.load_deployment(path)

    def test_scada_tls_private_key_must_be_protected_before_process_start(self):
        record,release=install_fixture(self.directory)
        config=Path(record['configRefs']['scada'])
        credential=self.directory/'tls.pem'
        credential.write_text('not a real key'); credential.chmod(0o644)
        config.write_text(json.dumps({'schemaVersion':1,'identity':{'enabled':False},'forwardIngress':{'enabled':True,
                         'caCertificatePath':str(credential),'serverCertificatePath':str(credential),
                         'serverPrivateKeyPath':str(credential)}}))
        with self.assertRaisesRegex(ValueError,'permissions'):
            runtime.start(record,release,timeout=1)
        self.assertFalse((Path(record['dataDir'])/'.runtime/pending-start.json').exists())

    def test_service_mapping_must_match_component_and_scenario(self):
        record,_=install_fixture(self.directory)
        record['services']['Scada']='powercomm-forwarder.service'
        path=Path(record['prefix'])/'deployment.json'
        path.write_text(json.dumps(record))
        with self.assertRaisesRegex(ValueError,'service inventory'):
            runtime.load_deployment(path)

    def test_record_configuration_and_state_reject_nonobjects_duplicate_keys_and_bad_types(self):
        record,_=install_fixture(self.directory)
        path=Path(record['prefix'])/'deployment.json'
        original=path.read_text()
        for content in ('[]','{"schemaVersion":1,"schemaVersion":1}'):
            path.write_text(content)
            with self.subTest(content=content),self.assertRaises(ValueError):
                runtime.load_deployment(path)
        path.write_text(original)
        config=Path(record['configRefs']['scada'])
        for content in ('[]','{"schemaVersion":1,"schemaVersion":1}',
                        '{"schemaVersion":true}', '{"schemaVersion":1,"identity":[]}'):
            config.write_text(content)
            with self.subTest(content=content),self.assertRaises(ValueError):
                runtime.configuration(record,'Scada')
        directory=Path(record['dataDir'])/'.runtime'; directory.mkdir(mode=0o700)
        state=directory/'runtime-state.json'
        for content in ('[]','{"schemaVersion":1,"schemaVersion":1,"processes":{}}',
                        '{"schemaVersion":true,"processes":{}}',
                        '{"schemaVersion":1,"processes":{"Scada":{"pid":true}}}'):
            state.write_text(content); state.chmod(0o600)
            with self.subTest(content=content),self.assertRaises(ValueError): runtime.load_state(directory)


if __name__=='__main__': unittest.main()
