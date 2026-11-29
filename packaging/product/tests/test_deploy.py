import json
from pathlib import Path
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import patch

from fixtures import deploy, install_fixture, make_package, package
import release_update
import runtime


class DeployTests(unittest.TestCase):
    def setUp(self):
        self.temporary=tempfile.TemporaryDirectory()
        self.addCleanup(self.temporary.cleanup)
        self.directory=Path(self.temporary.name)

    def test_scene_role_matrix_and_plan_are_read_only(self):
        expected={('forward','combined'):['Forward','Scada'],('auxiliary','combined'):['Forward','Scada'],
                  ('central','center'):['Scada'],('central','node'):['Forward']}
        for (scenario,role),components in expected.items():
            plan=deploy.scenario_plan(scenario,role,prefix=self.directory/'p',config_dir=self.directory/'c',data_dir=self.directory/'d')
            self.assertEqual(plan['components'],components)
            self.assertFalse(plan['startsServices']); self.assertFalse(plan['modifiesDatabase'])
            self.assertEqual(set(plan['requirements']),set(components))
            self.assertEqual([item['component'] for item in plan['serviceActions']],components)
            self.assertTrue(all(item['action']=='install-reference' and not item['startsService']
                                for item in plan['serviceActions']))
        self.assertEqual(list(self.directory.iterdir()),[])
        with self.assertRaises(ValueError): deploy.scenario_plan('forward','standalone')
        with self.assertRaises(ValueError): deploy.scenario_plan('central','standalone')

    def test_new_install_rejects_unconfigured_business(self):
        plan = deploy.scenario_plan('unconfigured', 'combined', prefix=self.directory/'prefix',
                                    config_dir=self.directory/'config', data_dir=self.directory/'data')
        with self.assertRaisesRegex(ValueError, 'installation-time business'):
            deploy.install_package(self.directory/'unused', plan, check_runtime=False)
        self.assertFalse((self.directory/'prefix').exists())

    def test_unconfigured_combined_uses_v4_sqlite_without_fixed_business(self):
        for role in ('center', 'node'):
            with self.assertRaises(ValueError):
                deploy.scenario_plan('unconfigured', role, prefix=self.directory/'p',
                                     config_dir=self.directory/'c', data_dir=self.directory/'d')
        record, _ = install_fixture(self.directory, 'unconfigured', 'combined')
        self.assertEqual(record['schemaVersion'], 4)
        self.assertTrue((Path(record['dataDir'])/'scada/instance.sqlite').is_file())
        self.assertEqual(record['components'], ['Forward', 'Scada'])
        self.assertNotIn('businessPresentation', json.loads(Path(record['configRefs']['scada']).read_text()))
        path = Path(record['prefix']) / 'deployment.json'
        self.assertEqual(runtime.load_deployment(path)[0]['scenario'], 'unconfigured')
        record['schemaVersion'] = 2
        path.write_text(json.dumps(record))
        with self.assertRaisesRegex(ValueError, 'version'):
            runtime.load_deployment(path)

    def test_fixed_v2_cannot_claim_v3(self):
        record, _ = install_fixture(self.directory, 'forward', 'combined')
        path = Path(record['prefix']) / 'deployment.json'
        self.assertEqual(runtime.load_deployment(path)[0]['schemaVersion'], 2)
        record['schemaVersion'] = 3
        path.write_text(json.dumps(record))
        with self.assertRaisesRegex(ValueError, 'version'):
            runtime.load_deployment(path)

    def test_selective_center_install_has_no_forward_files_or_configuration(self):
        record,release=install_fixture(self.directory)
        self.assertFalse((release/'bin/powercomm-forwarderd').exists())
        self.assertFalse((release/'lib/libforward.so').exists())
        self.assertFalse((Path(record['dataDir'])/'forward').exists())
        self.assertFalse((Path(record['configDir'])/'forward').exists())
        manifest=package.verify_package(release,False)
        self.assertEqual(manifest['components'],['Scada'])
        self.assertEqual(set(manifest['requiredFiles']),{'Scada'})
        self.assertEqual(set(record['configRefs']),{'scada','scadaSecrets'})
        self.assertTrue(manifest['sourceManifestSha256'])

    def test_program_update_preserves_existing_paths_and_component_selection(self):
        previous, old_release = install_fixture(self.directory)
        prefix = Path(previous['prefix'])
        source = self.directory / 'candidate'
        manifest = make_package(source)
        manifest['packageId'] = 'fixture-2'
        (source / 'manifest.json').write_text(json.dumps(manifest))
        config = Path(previous['configRefs']['scada'])
        original_config = config.read_bytes()
        project = Path(previous['dataDir']) / 'scada' / 'existing-project'
        project.write_text('preserved')

        with patch.object(release_update, 'service_running', return_value=False), \
                patch.object(release_update, 'stop_release'), patch.object(release_update, 'start_release') as start:
            result = release_update.update(prefix, source, {})

        updated, release, _ = runtime.load_deployment(prefix / 'deployment.json')
        self.assertEqual(result['status'], 'updated')
        self.assertEqual(updated, dict(previous, packageId='fixture-2',
                                       sourceManifestSha256=updated['sourceManifestSha256']))
        self.assertFalse((release / 'bin/powercomm-forwarderd').exists())
        self.assertTrue(old_release.is_dir())
        self.assertFalse((prefix / 'pending-update.json').exists())
        self.assertEqual(config.read_bytes(), original_config)
        self.assertEqual(project.read_text(), 'preserved')
        start.assert_not_called()

    def test_program_update_restores_previous_release_if_start_fails(self):
        previous, old_release = install_fixture(self.directory)
        prefix = Path(previous['prefix'])
        source = self.directory / 'candidate'
        manifest = make_package(source)
        manifest['packageId'] = 'fixture-broken'
        (source / 'manifest.json').write_text(json.dumps(manifest))

        with patch.object(release_update, 'service_running', return_value=True), \
                patch.object(release_update, 'stop_release') as stop, \
                patch.object(release_update, 'start_release', side_effect=[RuntimeError('startup failed'), None]) as start:
            with self.assertRaisesRegex(release_update.UpdateError, 'previous release was restored'):
                release_update.update(prefix, source, {})

        restored, release, _ = runtime.load_deployment(prefix / 'deployment.json')
        self.assertEqual(restored, previous)
        self.assertEqual(release, old_release)
        self.assertEqual([call.args[0]['packageId'] for call in stop.call_args_list],
                         ['fixture-1', 'fixture-broken'])
        self.assertEqual([call.args[0]['packageId'] for call in start.call_args_list],
                         ['fixture-broken', 'fixture-1'])
        self.assertFalse((prefix / 'pending-update.json').exists())

    def test_forward_combined_install_has_one_entry_and_scoped_local_node(self):
        record,release=install_fixture(self.directory,'forward','combined')
        self.assertEqual(record['schemaVersion'],2)
        self.assertTrue((release/'bin/powercommscada-server').exists())
        self.assertFalse((release/'web').exists())
        config=json.loads(Path(record['configRefs']['forward']).read_text())
        center=json.loads(Path(record['configRefs']['scada']).read_text())
        self.assertEqual(config['mode'],'managed')
        self.assertNotIn('managementTokenFile',config)
        self.assertTrue(config['allowFirstActivation'])
        self.assertEqual(center['businessPresentation'],'forward')
        registration=center['forwardIngress']['registrations'][0]
        self.assertEqual(registration['projectIds'],['default-project'])
        self.assertEqual(registration['nodeId'],config['nodeId'])
        for key in ('caFile','certificateFile','privateKeyFile'):
            self.assertEqual(Path(config['scada'][key]).stat().st_mode&0o777,0o600)

    def test_install_does_not_overwrite_existing_deployment_or_data(self):
        record,_=install_fixture(self.directory)
        before=Path(record['configRefs']['scada']).read_bytes()
        plan=deploy.scenario_plan('central','node',prefix=self.directory/'prefix',config_dir=self.directory/'config',data_dir=self.directory/'data')
        with self.assertRaisesRegex(ValueError,'existing'):
            deploy._stage_installation(self.directory/'source',plan,check_runtime=False)
        self.assertEqual(Path(record['configRefs']['scada']).read_bytes(),before)

    def test_existing_empty_directory_is_not_adopted(self):
        source=self.directory/'source'; make_package(source)
        data=self.directory/'data'; data.mkdir(mode=0o750)
        plan=deploy.scenario_plan('central','center',prefix=self.directory/'prefix',config_dir=self.directory/'config',data_dir=data)
        with self.assertRaises(ValueError): deploy._stage_installation(source,plan,check_runtime=False)
        self.assertEqual(data.stat().st_mode&0o777,0o750)
        self.assertFalse((self.directory/'prefix').exists())

    def test_directory_created_during_verification_is_never_chmodded_or_adopted(self):
        source=self.directory/'source'; make_package(source)
        config=self.directory/'config'
        plan=deploy.scenario_plan('central','center',prefix=self.directory/'prefix',config_dir=config,data_dir=self.directory/'data')
        verifier=deploy.verify_package
        def raced_verify(*args,**kwargs):
            result=verifier(*args,**kwargs)
            config.mkdir(mode=0o750)
            (config/'sentinel').write_text('operator owned')
            return result
        with patch.object(deploy,'verify_package',side_effect=raced_verify):
            with self.assertRaises(FileExistsError): deploy._stage_installation(source,plan,check_runtime=False)
        self.assertEqual((config/'sentinel').read_text(),'operator owned')
        self.assertEqual(config.stat().st_mode&0o777,0o750)
        self.assertEqual([item.name for item in config.iterdir()],['sentinel'])
        self.assertFalse((self.directory/'data').exists())
        self.assertTrue((self.directory/'prefix/pending-install.json').exists())

    def test_plan_package_checks_hashes_without_executing_payload(self):
        source=self.directory/'source'; make_package(source)
        plan=deploy.scenario_plan('central','node',prefix=self.directory/'prefix',config_dir=self.directory/'config',data_dir=self.directory/'data')
        with patch.object(package,'verify_runtime',side_effect=AssertionError('must not execute')):
            report=deploy.plan_package(plan,source)
        self.assertIn('managed-tls-credentials',report['requirements']['Forward'])
        self.assertEqual(report['serviceActions'][0]['service'],'powercomm-forwarder-managed.service')
        self.assertGreater(report['package']['selectedFileCount'],0)
        self.assertGreater(report['package']['selectedBytes'],0)
        self.assertIn('libforward.so',report['package']['bundledLibraries'])
        self.assertNotIn('libscada.so',report['package']['bundledLibraries'])
        self.assertFalse((self.directory/'prefix').exists())
        self.assertFalse((self.directory/'config').exists())

    def test_selected_manifest_prunes_runtime_library_and_probe_summaries(self):
        source=self.directory/'source'; manifest=make_package(source)
        manifest.update(bundledLibraries=['libforward.so','libscada.so','libshared.so'],
                        runtimeProbe={'Forward':'forward evidence','Scada':'scada evidence'})
        (source/'manifest.json').write_text(json.dumps(manifest))
        plan=deploy.scenario_plan('forward','node',prefix=self.directory/'prefix',config_dir=self.directory/'config',data_dir=self.directory/'data')
        record=deploy._stage_installation(source,plan,check_runtime=False)
        selected=package.load_json_object((Path(record['prefix'])/'current').resolve()/'manifest.json')
        self.assertNotIn('libscada.so',selected['bundledLibraries'])
        self.assertEqual(selected['runtimeProbe'],{'Forward':'forward evidence'})

    def test_systemd_rejects_paths_hidden_by_unit_sandbox(self):
        for prefix in ('/home/service/product','/root/product','/tmp/product','/var/tmp/product','/run/user/1000/product'):
            with self.subTest(prefix=prefix),self.assertRaisesRegex(ValueError,'ProtectHome'):
                deploy.scenario_plan('central','center',mode='systemd',prefix=Path(prefix))

    def test_systemd_account_requires_matching_dedicated_group(self):
        record,_=install_fixture(self.directory)
        account=SimpleNamespace(pw_uid=990,pw_gid=991,pw_shell='/usr/sbin/nologin')
        for group in (KeyError('missing'),SimpleNamespace(gr_gid=992),SimpleNamespace(gr_gid=0)):
            with self.subTest(group=group),patch.object(deploy.pwd,'getpwnam',return_value=account),\
                    patch.object(deploy.grp,'getgrnam',side_effect=group if isinstance(group,Exception) else None,
                                 return_value=group),patch.object(deploy.os,'chown') as chown:
                with self.assertRaisesRegex(ValueError,'group|GID'):
                    deploy.provision_system(record,self.directory)
                chown.assert_not_called()

    def test_interrupted_install_retains_journal_and_refuses_implicit_retry(self):
        source=self.directory/'source'; make_package(source)
        plan=deploy.scenario_plan('central','center',prefix=self.directory/'prefix',config_dir=self.directory/'config',data_dir=self.directory/'data')
        with patch.object(deploy,'create_configuration',side_effect=RuntimeError('interrupted')):
            with self.assertRaises(RuntimeError): deploy._stage_installation(source,plan,check_runtime=False)
        self.assertTrue((self.directory/'prefix/pending-install.json').exists())
        with self.assertRaises(ValueError): deploy._stage_installation(source,plan,check_runtime=False)

    def test_systemd_units_do_not_bind_forward_lifecycle_to_scada(self):
        record,_=install_fixture(self.directory,'auxiliary','combined')
        for component in record['components']:
            unit=deploy.service_unit(record,component)
            self.assertNotIn('Requires=',unit); self.assertNotIn('BindsTo=',unit)
        self.assertIn('Type=simple',deploy.service_unit(record,'Scada'))
        self.assertIn('RestartPreventExitStatus=4',deploy.service_unit(record,'Scada'))
        self.assertNotIn('RestartPreventExitStatus=',deploy.service_unit(record,'Forward'))
        self.assertIn('ready --deployment',deploy.service_unit(record,'Scada'))
        self.assertIn('Type=notify',deploy.service_unit(record,'Forward'))
        self.assertIn('Conflicts=powercomm-forwarder.service',deploy.service_unit(record,'Forward'))


if __name__=='__main__': unittest.main()
