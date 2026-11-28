import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

from fixtures import PRODUCT
sys.path.insert(0, str(PRODUCT))
import pdf_runtime
import pdf_permissions
import runtime


class PdfRuntimeTests(unittest.TestCase):
    def setUp(self):
        permissions = patch.object(pdf_permissions, 'prepare')
        self.permissions = permissions.start()
        self.addCleanup(permissions.stop)
        self.temporary = tempfile.TemporaryDirectory(prefix='pc-pdf-runtime-test-')
        self.addCleanup(self.temporary.cleanup)
        self.base = Path(self.temporary.name)
        self.release = self.base / 'release'
        payload = self.release / pdf_runtime.PAYLOAD
        wheels = payload / 'wheels'
        wheels.mkdir(parents=True)
        (wheels / 'pip-26.3-py3-none-any.whl').write_bytes(b'bootstrap wheel')
        (wheels / 'parser-1-py3-none-any.whl').write_bytes(b'parser wheel')
        (payload / 'requirements.lock').write_text('pip==26.3\nparser==1\n')
        self.metadata = {'schemaVersion': 1, **pdf_runtime.python_identity(),
                         'requirementsSha256': pdf_runtime.digest(payload / 'requirements.lock'),
                         'wheels': {p.name: pdf_runtime.digest(p) for p in wheels.iterdir()}}
        (payload / 'wheels.json').write_text(json.dumps(self.metadata))
        worker = self.release / pdf_runtime.WORKER
        worker.parent.mkdir(parents=True)
        worker.write_text('print("trusted package worker")')
        self.sha = pdf_runtime.payload(self.release)[1]
        self.proof = {'versions': {'pymupdf': '2.2'}, 'sandbox': '/usr/bin/bwrap', 'pageCount': 1}

    def test_tampered_missing_or_extra_wheels_are_rejected(self):
        directory = self.release / pdf_runtime.PAYLOAD / 'wheels'
        wheel = directory / 'parser-1-py3-none-any.whl'
        wheel.write_bytes(b'changed')
        with self.assertRaisesRegex(ValueError, '摘要'):
            pdf_runtime.payload(self.release)
        wheel.unlink()
        with self.assertRaisesRegex(ValueError, '不完整'):
            pdf_runtime.payload(self.release)

    def test_python_abi_and_architecture_must_match_before_environment_creation(self):
        for key in ('python', 'machine', 'implementation'):
            metadata = {**self.metadata, key: 'other'}
            (self.release / pdf_runtime.PAYLOAD / 'wheels.json').write_text(json.dumps(metadata))
            with self.subTest(key=key), self.assertRaisesRegex(ValueError, '不匹配'):
                pdf_runtime.payload(self.release)

    def test_missing_sandbox_does_not_create_an_environment(self):
        destination = self.base / 'environment'
        with patch.object(pdf_runtime.shutil, 'which', return_value=None):
            with self.assertRaisesRegex(ValueError, '尚未清理'):
                pdf_runtime.prepare(self.release, destination)
        self.assertFalse(destination.exists())

    def test_prepare_uses_bundled_pip_and_never_a_network_or_global_install(self):
        destination = self.base / 'environment'
        with patch.object(pdf_runtime.shutil, 'which', return_value='/usr/bin/bwrap'), \
             patch.object(pdf_runtime.venv, 'EnvBuilder') as builder, \
             patch.object(pdf_runtime.subprocess, 'run', return_value=subprocess.CompletedProcess([], 0)) as run, \
             patch.object(pdf_runtime, 'check_environment', return_value=self.proof):
            pdf_runtime.prepare(self.release, destination)
        builder.assert_called_once_with(with_pip=False, symlinks=True)
        command = run.call_args.args[0]
        self.assertEqual(command[0], str(destination / 'bin/python'))
        for flag in ('-I', '--isolated', '--no-index', '--no-deps', '--no-compile'):
            self.assertIn(flag, command)
        self.assertIn(str(self.release / pdf_runtime.PAYLOAD / 'wheels'), command)
        self.assertNotIn('--index-url', command)
        self.permissions.assert_not_called()
        self.assertEqual(runtime.load_json_object(destination / pdf_runtime.MARKER)['payloadSha256'], self.sha)

    def test_failed_model_or_worker_self_check_removes_only_new_environment(self):
        destination = self.base / 'environment'
        sentinel = self.base / 'old-service'
        sentinel.write_text('keep')
        with patch.object(pdf_runtime.shutil, 'which', return_value='/usr/bin/bwrap'), \
             patch.object(pdf_runtime.venv, 'EnvBuilder'), \
             patch.object(pdf_runtime.subprocess, 'run', return_value=subprocess.CompletedProcess([], 0)), \
             patch.object(pdf_runtime, 'check_environment', side_effect=ValueError('models unavailable')):
            with self.assertRaisesRegex(ValueError, 'models unavailable'):
                pdf_runtime.prepare(self.release, destination)
        self.assertFalse(destination.exists())
        self.assertEqual(sentinel.read_text(), 'keep')

    def test_sandbox_exposes_runtime_and_worker_but_unshares_network(self):
        environment = self.base / 'environment'
        (environment / 'bin').mkdir(parents=True)
        (environment / 'bin/python').symlink_to(sys.executable)
        arguments = pdf_runtime.sandbox_arguments(environment, self.release / pdf_runtime.WORKER, self.base)
        self.assertIn('--unshare-all', arguments)
        self.assertIn('--die-with-parent', arguments)
        self.assertIn('/runtime', arguments)
        self.assertIn('/worker.py', arguments)
        self.assertNotIn('--share-net', arguments)
        self.assertNotIn(str(Path.home()), arguments)

    def prepared(self):
        environment = self.base / 'prepared'
        environment.mkdir()
        runtime.atomic_json(environment / pdf_runtime.MARKER, {'payloadSha256': self.sha})
        return environment

    def record(self):
        config = self.base / 'instance/config/scada'
        config.mkdir(parents=True)
        file = config / 'server.json'
        runtime.atomic_json(file, {'identity': {'enabled': True}, 'control': {'enabled': False}})
        return {'scenario': 'auxiliary', 'configDir': str(config.parent), 'configRefs': {'scada': str(file)}}

    def test_configuration_enables_auxiliary_only_and_preserves_other_settings(self):
        record = self.record()
        prepared = self.prepared()
        with patch.object(pdf_runtime, 'check_environment', return_value=self.proof):
            enabled = pdf_runtime.configure(record, self.release, prepared=prepared)
        settings = runtime.load_json_object(Path(record['configRefs']['scada']))
        self.assertTrue(enabled['enabled'])
        self.assertEqual(settings['identity'], {'enabled': True})
        self.assertEqual(settings['control'], {'enabled': False})
        self.assertTrue(Path(enabled['pythonEnvironmentPath']).is_dir())
        self.assertFalse(prepared.exists())
        self.assertEqual(enabled['workerPath'], str(self.release / pdf_runtime.WORKER))
        with patch.object(pdf_runtime, 'payload') as payload:
            for business in ('forward', 'central'):
                self.assertIsNone(pdf_runtime.configure({'scenario': business}, self.release))
            payload.assert_not_called()

    def test_failed_relocated_environment_keeps_original_configuration(self):
        record = self.record()
        config = Path(record['configRefs']['scada'])
        original = config.read_bytes()
        with patch.object(pdf_runtime, 'check_environment', side_effect=ValueError('unavailable')):
            with self.assertRaisesRegex(ValueError, 'unavailable'):
                pdf_runtime.configure(record, self.release, prepared=self.prepared())
        self.assertEqual(config.read_bytes(), original)
        self.assertFalse(any(config.parent.glob('pdf-runtime-*')))

    def test_runtime_symlink_cannot_redirect_preparation_into_another_instance(self):
        record = self.record()
        target = self.base / 'other-instance'
        target.mkdir()
        (Path(record['configDir']) / 'scada' / ('pdf-runtime-' + self.sha[:16])).symlink_to(target)
        with self.assertRaisesRegex(ValueError, '符号链接'):
            pdf_runtime.configure(record, self.release)
        self.assertEqual(list(target.iterdir()), [])

    def test_user_service_preflight_rejects_failure_and_invalid_proof(self):
        for result in (subprocess.CompletedProcess([], 1, '', 'denied'),
                       subprocess.CompletedProcess([], 0, '{}\n', ''),
                       subprocess.CompletedProcess([], 0, '[]\n', '')):
            with self.subTest(result=result), patch.object(pdf_runtime.subprocess, 'run', return_value=result):
                with self.assertRaisesRegex(ValueError, '尚未清理旧实例'):
                    pdf_runtime.check_user_service_environment(self.release, self.base / 'environment')

    def test_cli_preflight_does_not_modify_verified_helper_files(self):
        helpers = self.base / 'helpers'; helpers.mkdir()
        for name in ('pdf_runtime.py', 'pdf_permissions.py', 'runtime.py', 'package.py'):
            (helpers / name).write_bytes((PRODUCT / name).read_bytes())
        previous = {p.name: p.read_bytes() for p in helpers.iterdir()}
        result = subprocess.run([sys.executable, str(helpers / 'pdf_runtime.py'), '--help'],
                                capture_output=True, text=True, check=True)
        self.assertIn('--check', result.stdout)
        self.assertEqual({p.name: p.read_bytes() for p in helpers.iterdir()}, previous)


if __name__ == '__main__':
    unittest.main()
