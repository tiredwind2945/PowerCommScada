"""Orchestration tests; external database, systemd, network and filesystem are mocked."""
from contextlib import ExitStack
import json
import os
import tempfile
from pathlib import Path
from types import SimpleNamespace
import unittest
from urllib.error import HTTPError
from unittest.mock import patch, Mock

from fixtures import deploy  # adds product directory to sys.path
import one_click


class OneClickTests(unittest.TestCase):
    def setUp(self):
        self.args = SimpleNamespace(
            review_account=True, https_port=8443, certificate=None, private_key=None,
            self_signed_review=True, access_host='192.0.2.10', package=Path('/trusted/package.tar.gz'),
            allow_development_package=True, mysql_socket=Path('/run/mysql/mysql.sock'), mysql_port=3306,
            mysql_defaults=None, prefix=Path('/opt/powercomm'), config_dir=Path('/etc/powercomm'),
            data_dir=Path('/var/lib/powercomm'))
        self.record = {'configRefs': {'scada': '/etc/powercomm/scada/server.json',
                                       'scadaSecrets': '/etc/powercomm/scada/secrets.env'},
                       'services': {'Scada': 'powercomm-scada.service', 'Forward': 'powercomm-forwarder-managed.service'}}
        self.config = {'http': {'listenAddress': '127.0.0.1'},
                       'identity': {'allowedOrigins': ['http://127.0.0.1:8000'], 'mysql': {}}}
        self.proxy = {'host': '192.0.2.10', 'listenPort': 8443, 'origin': 'https://192.0.2.10:8443', 'certificate': '/var/lib/powercomm/scada/https-proxy/cert.pem',
                      'certificateType': 'self-signed-evaluation', 'sha256': 'A', 'notAfter': 'future'}
        names = ['business_init.py', 'https_proxy.py', 'https_verify.py', 'one_click.py', 'preflight.py', 'prepare_mysql.py']
        manifest = {'packageId': 'fixture-1', 'releaseEligible': False,
                    'files': {'share/powercomm/product/' + n: {} for n in names},
                    'platform': {'system': 'Linux', 'machine': 'x86_64'}}
        status = {'components': {'Scada': {'processReady': True}, 'Forward': {'processReady': True}}}
        self.stack = ExitStack()
        self.addCleanup(self.stack.close)
        self.calls = []
        def replace(name, value=None, effect=None):
            obj = self.stack.enter_context(patch(name, return_value=value, side_effect=effect))
            return obj
        replace('one_click.os.geteuid', 0)
        replace('one_click.https_proxy._host', ('192.0.2.10', '192.0.2.10', 'IP'))
        self.package_check = replace('one_click._read_manifest', manifest, lambda *_: self.step('package', manifest))
        self.preflight = replace('one_click.preflight.collect_preflight', effect=lambda *_a, **_k: self.step('preflight', {'ready': True, 'checks': []}))
        self.host_check = replace('one_click.preflight.check_access_host',
            effect=lambda *_a: self.step('host-check', {'name': 'access-host', 'status': 'ok', 'detail': 'local'}))
        replace('one_click.shutil.which', '/usr/sbin/nginx')
        self.db_inspect = replace('one_click.prepare_mysql.inspect_mysql', effect=lambda **_k: self.step('inspect', {}))
        # Isolate filesystem checks, including /etc unit presence and resolve().
        replace('pathlib.Path.exists', False)
        replace('pathlib.Path.resolve', Path('/opt/powercomm/releases/pkg'))
        self.install = replace('one_click.deploy._stage_installation', effect=lambda *_a, **_k: self.step('install', self.record))
        self.event = replace('one_click._event', effect=lambda _p, stage: self.calls.append('event:' + stage))
        replace('one_click.pwd.getpwnam', SimpleNamespace(pw_uid=1001, pw_gid=1001))
        replace('one_click.secrets.token_hex', '1234567890abcdef')
        self.empty = replace('one_click.business_init.provision_empty', effect=lambda *_a, **_k: self.step('store'))
        self.audit_directory = replace('one_click._provision_audit_directory', effect=lambda *_a: self.step('audit-directory'))
        replace('one_click.https_proxy.prepare_https', effect=lambda *_a, **_k: self.step('https', self.proxy))
        replace('one_click._give_proxy_to_service')
        replace('one_click.runtime.load_json_object', self.config)
        self.config_write = replace('one_click._replace_new_config')
        self.db_prepare = replace('one_click.prepare_mysql.prepare', effect=lambda **_k: self.step('database'))
        replace('one_click.https_proxy.install_systemd_service', effect=lambda *_a, **_k: self.step('unit'))
        replace('one_click._systemctl', effect=lambda *args: self.calls.append('systemctl:' + args[0]))
        self.https_verify = replace('one_click.https_verify.verify_https', effect=lambda *_a, **_k: self.step('https-verify'))
        replace('one_click.runtime.start', effect=lambda *_a: self.step('start'))
        self.admin = replace('one_click._admin_session', effect=lambda: self.step('admin', ('actual-user-id', '7')))
        self.grant = replace('one_click.business_init.grant_first_admin', effect=lambda *_a, **_k: self.step('grant', {'validUntil': 'future'}))
        self.status = replace('one_click.runtime.status', effect=lambda *_a: self.step('status', status))

    def step(self, name, value=None):
        self.calls.append(name)
        return value

    def test_success_orders_checks_and_grants_exact_authenticated_identity(self):
        result = one_click.install(self.args)
        self.assertTrue(result['installed'])
        self.assertFalse(result['browserLoginVerified'])
        self.assertFalse(result['businessChainVerified'])
        self.assertLess(self.calls.index('package'), self.calls.index('preflight'))
        self.assertLess(self.calls.index('preflight'), self.calls.index('host-check'))
        self.assertLess(self.calls.index('host-check'), self.calls.index('inspect'))
        self.assertLess(self.calls.index('inspect'), self.calls.index('install'))
        self.assertLess(self.calls.index('database'), self.calls.index('start'))
        self.assertLess(self.calls.index('start'), self.calls.index('admin'))
        self.assertLess(self.calls.index('admin'), self.calls.index('grant'))
        self.assertLess(self.calls.index('grant'), self.calls.index('https-verify'))
        self.assertLess(self.calls.index('https-verify'), self.calls.index('systemctl:enable'))
        self.https_verify.assert_called_once_with('192.0.2.10', 8443, 'A', expected_subject='actual-user-id', expected_authz_version='7')
        plan = self.install.call_args.args[1]
        self.assertEqual((plan['schemaVersion'], plan['scenario'], plan['role']), (3, 'unconfigured', 'combined'))
        self.assertTrue(self.install.call_args.kwargs['provision_system_services'])
        self.assertIs(self.install.call_args.kwargs['allow_unconfigured'], True)
        store, instance = self.empty.call_args.args
        self.assertEqual(store, Path('/var/lib/powercomm/scada/business-selection'))
        self.assertEqual(self.empty.call_args.kwargs, {'uid': 1001, 'gid': 1001})
        self.assertEqual(self.grant.call_args.args, (store, instance, 'actual-user-id', '7'))
        cfg = self.config_write.call_args.args[1]
        self.assertNotIn('businessPresentation', cfg)
        self.assertEqual(cfg['businessSelection'], {'directory': str(store), 'instanceId': instance})
        self.assertEqual(cfg['auditJournal'], {'directory': '/var/lib/powercomm/scada/audit-journal', 'instanceId': instance, 'maximumBytes': 64 * 1024 * 1024})
        self.audit_directory.assert_called_once_with(Path('/var/lib/powercomm/scada/audit-journal'), 1001, 1001)
        self.assertIn('https://192.0.2.10:8443', cfg['identity']['allowedOrigins'])

    def test_check_mode_is_read_only_and_stops_after_database_inspection(self):
        self.args.check = True
        report = one_click.install(self.args)
        self.assertFalse(report['installed'])
        self.assertTrue(report['preflightOnly'])
        self.assertEqual(report['packageId'], 'fixture-1')
        self.db_inspect.assert_called_once()
        self.install.assert_not_called()
        self.event.assert_not_called()
        self.empty.assert_not_called()
        self.audit_directory.assert_not_called()
        self.config_write.assert_not_called()
        self.db_prepare.assert_not_called()
        self.admin.assert_not_called()
        self.grant.assert_not_called()
        self.https_verify.assert_not_called()
        self.status.assert_not_called()
        self.assertNotIn('start', self.calls)
        self.assertFalse(any(item.startswith('systemctl:') for item in self.calls))

    def test_failed_preflight_or_database_inspection_never_writes(self):
        self.preflight.side_effect = lambda *_a, **_k: {'ready': False, 'checks': [{'status': 'error', 'name': 'port', 'detail': 'occupied'}]}
        with self.assertRaises(one_click.InstallationError):
            one_click.install(self.args)
        self.db_inspect.assert_not_called()
        self.install.assert_not_called()
        self.event.assert_not_called()
        self.preflight.side_effect = lambda *_a, **_k: {'ready': True, 'checks': []}
        self.db_inspect.side_effect = RuntimeError('cannot establish database state')
        with self.assertRaises(RuntimeError):
            one_click.install(self.args)
        self.install.assert_not_called()
        self.event.assert_not_called()

    def test_nonlocal_access_ip_stops_before_mutation(self):
        self.host_check.side_effect = lambda *_: {'name': 'access-host', 'status': 'error', 'detail': 'not local'}
        with self.assertRaises(one_click.InstallationError):
            one_click.install(self.args)
        self.db_inspect.assert_not_called()
        self.install.assert_not_called()
        self.event.assert_not_called()

    def test_existing_config_or_database_failure_preserves_incomplete_state(self):
        self.config['businessPresentation'] = 'forward'
        with self.assertRaises(one_click.InstallationError):
            one_click.install(self.args)
        self.config_write.assert_not_called()
        self.db_prepare.assert_not_called()
        self.assertNotIn('start', self.calls)
        self.assertNotIn('event:complete', self.calls)
        self.config.pop('businessPresentation')
        self.db_prepare.side_effect = RuntimeError('unknown database outcome')
        with self.assertRaises(RuntimeError):
            one_click.install(self.args)
        self.assertNotIn('start', self.calls)
        self.assertNotIn('event:complete', self.calls)

    def test_failed_login_or_failed_readiness_cannot_report_complete(self):
        self.admin.side_effect = one_click.InstallationError('login failed')
        with self.assertRaises(one_click.InstallationError):
            one_click.install(self.args)
        self.grant.assert_not_called()
        self.assertNotIn('event:complete', self.calls)
        self.admin.side_effect = lambda: ('actual-user-id', '7')
        self.status.side_effect = lambda *_a: {'components': {'Scada': {'processReady': False}}}
        with self.assertRaises(one_click.InstallationError):
            one_click.install(self.args)
        self.assertNotIn('event:complete', self.calls)


class ProxyOwnershipTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.base = Path(self.temp.name)
        self.proxy = self.base / 'proxy'
        self.proxy.mkdir(mode=0o700)
        self.real_fstat = os.fstat
        self.transferred = []
        # The helper is root-only. Simulate its fstat and fchown, while keeping
        # real descriptors, directory traversal, and O_NOFOLLOW behavior.
        def root_owned(fd):
            info = self.real_fstat(fd)
            return SimpleNamespace(st_uid=0, st_mode=info.st_mode, st_nlink=info.st_nlink,
                                   st_ino=info.st_ino, st_dev=info.st_dev)
        def transfer(fd, uid, gid):
            info = self.real_fstat(fd)
            self.transferred.append(((info.st_dev, info.st_ino), uid, gid))
        fstat = patch.object(one_click.os, 'fstat', side_effect=root_owned)
        fchown = patch.object(one_click.os, 'fchown', side_effect=transfer)
        fstat.start()
        fchown.start()
        self.addCleanup(fstat.stop)
        self.addCleanup(fchown.stop)

    def inode(self, path):
        info = path.stat()
        return info.st_dev, info.st_ino

    def test_all_descendants_transferred_before_their_parent(self):
        directory = self.proxy / 'child'
        directory.mkdir()
        child_file = directory / 'config'
        child_file.write_text('config')
        root_file = self.proxy / 'cert'
        root_file.write_text('cert')
        one_click._give_proxy_to_service(self.proxy, 1001, 1002)
        seen = [item[0] for item in self.transferred]
        self.assertEqual(set(seen), {self.inode(self.proxy), self.inode(directory),
                                     self.inode(child_file), self.inode(root_file)})
        self.assertLess(seen.index(self.inode(child_file)), seen.index(self.inode(directory)))
        self.assertEqual(seen[-1], self.inode(self.proxy))
        self.assertTrue(all(item[1:] == (1001, 1002) for item in self.transferred))

    def test_symlink_cannot_transfer_external_target(self):
        outside = self.base / 'outside'
        outside.write_text('untouched')
        (self.proxy / 'linked').symlink_to(outside)
        with self.assertRaises(OSError):
            one_click._give_proxy_to_service(self.proxy, 1001, 1002)
        self.assertEqual(outside.read_text(), 'untouched')
        self.assertNotIn(self.inode(outside), [item[0] for item in self.transferred])
        self.assertNotIn(self.inode(self.proxy), [item[0] for item in self.transferred])

    def test_hardlink_to_external_file_is_rejected_before_chown(self):
        outside = self.base / 'outside'
        outside.write_text('untouched')
        os.link(outside, self.proxy / 'hardlinked')
        with self.assertRaises(one_click.InstallationError):
            one_click._give_proxy_to_service(self.proxy, 1001, 1002)
        self.assertEqual(outside.read_text(), 'untouched')
        self.assertNotIn(self.inode(outside), [item[0] for item in self.transferred])
        self.assertNotIn(self.inode(self.proxy), [item[0] for item in self.transferred])


class AdministratorCookieTests(unittest.TestCase):
    class Response:
        def __init__(self, data, headers=None, status=200):
            self.status = status
            self._data = json.dumps(data).encode()
            self.headers = Mock()
            self.headers.get_all.return_value = headers or []
        def __enter__(self):
            return self
        def __exit__(self, *_):
            return False
        def read(self, _limit):
            return self._data

    def test_active_cookie_is_not_overwritten_by_cleared_legacy_cookie(self):
        active = '__Secure-PowerCommSCADA-Session=active-token; Path=/api; Secure; SameSite=Strict; HttpOnly'
        cleared = '__Secure-PowerCommSCADA-Session=; Path=/api/v1; Secure; SameSite=Strict; HttpOnly; Max-Age=0'
        payload = {'user': {'userId': 'actual-user-id', 'username': 'admin', 'passwordChangeRequired': False},
                   'authzVersion': '7', 'csrfToken': 'csrf-token'}
        opener = Mock()
        opener.open.side_effect = [self.Response(payload, [active, cleared]), self.Response(payload),
                                   self.Response({'schemaVersion': '1', 'loggedOut': True}),
                                   HTTPError('http://127.0.0.1/api/v1/auth/me', 401, 'unauthorized', {}, None)]
        with patch('one_click.build_opener', return_value=opener):
            self.assertEqual(one_click._admin_session(), ('actual-user-id', '7'))
        me_request = opener.open.call_args_list[1].args[0]
        self.assertEqual(me_request.get_header('Cookie'), '__Secure-PowerCommSCADA-Session=active-token')
        self.assertEqual(opener.open.call_count, 4)
        logout_request = opener.open.call_args_list[2].args[0]
        self.assertEqual(logout_request.get_method(), 'POST')
        self.assertEqual(logout_request.full_url, 'http://127.0.0.1:8000/api/v1/auth/logout')
        self.assertEqual(logout_request.get_header('Origin'), 'http://127.0.0.1:8000')
        self.assertEqual(logout_request.get_header('Cookie'), '__Secure-PowerCommSCADA-Session=active-token')
        self.assertEqual(logout_request.get_header('X-csrf-token'), 'csrf-token')

    def test_logout_failure_does_not_claim_session_verification_succeeded(self):
        active = '__Secure-PowerCommSCADA-Session=active-token; Path=/api; Secure; HttpOnly'
        payload = {'user': {'userId': 'actual-user-id', 'username': 'admin', 'passwordChangeRequired': False},
                   'authzVersion': '7', 'csrfToken': 'csrf-token'}
        opener = Mock()
        opener.open.side_effect = [self.Response(payload, [active]), self.Response(payload),
                                   self.Response({'schemaVersion': '1', 'loggedOut': False}, status=503)]
        with patch('one_click.build_opener', return_value=opener):
            with self.assertRaises(one_click.InstallationError):
                one_click._admin_session()
        self.assertEqual(opener.open.call_count, 3)

    def test_identity_failure_still_logs_out(self):
        active = '__Secure-PowerCommSCADA-Session=active-token; Path=/api; Secure; HttpOnly'
        login = {'user': {'userId': 'actual-user-id'}, 'authzVersion': '7', 'csrfToken': 'csrf-token'}
        wrong = {'user': {'userId': 'other-user', 'username': 'admin', 'passwordChangeRequired': False}, 'authzVersion': '7'}
        opener = Mock()
        opener.open.side_effect = [self.Response(login, [active]), self.Response(wrong),
                                   self.Response({'schemaVersion': '1', 'loggedOut': True}),
                                   HTTPError('http://127.0.0.1/api/v1/auth/me', 401, 'unauthorized', {}, None)]
        with patch('one_click.build_opener', return_value=opener), self.assertRaises(one_click.InstallationError):
            one_click._admin_session()
        self.assertEqual(opener.open.call_count, 4)
        self.assertEqual(opener.open.call_args_list[2].args[0].get_method(), 'POST')

    def test_missing_csrf_reports_unknown_session(self):
        active = '__Secure-PowerCommSCADA-Session=active-token; Path=/api; Secure; HttpOnly'
        opener = Mock()
        opener.open.return_value = self.Response({'user': {'userId': 'u'}, 'authzVersion': '1'}, [active])
        with patch('one_click.build_opener', return_value=opener), self.assertRaisesRegex(one_click.InstallationError, '状态未知'):
            one_click._admin_session()
        self.assertEqual(opener.open.call_count, 1)

    def test_session_still_valid_after_logout_is_error(self):
        active = '__Secure-PowerCommSCADA-Session=active-token; Path=/api; Secure; HttpOnly'
        payload = {'user': {'userId': 'actual-user-id', 'username': 'admin', 'passwordChangeRequired': False},
                   'authzVersion': '7', 'csrfToken': 'csrf-token'}
        opener = Mock()
        opener.open.side_effect = [self.Response(payload, [active]), self.Response(payload),
                                   self.Response({'schemaVersion': '1', 'loggedOut': True}), self.Response(payload)]
        with patch('one_click.build_opener', return_value=opener), self.assertRaisesRegex(one_click.InstallationError, '退出失败'):
            one_click._admin_session()

    def test_duplicate_active_cookies_are_rejected(self):
        active = '__Secure-PowerCommSCADA-Session=one; Path=/api; Secure; HttpOnly'
        duplicate = '__Secure-PowerCommSCADA-Session=two; Path=/api; Secure; HttpOnly'
        opener = Mock()
        opener.open.return_value = self.Response({'user': {'userId': 'u'}, 'authzVersion': '1'}, [active, duplicate])
        with patch('one_click.build_opener', return_value=opener):
            with self.assertRaises(one_click.InstallationError):
                one_click._admin_session()
        self.assertEqual(opener.open.call_count, 1)


class AuditDirectoryProvisionTests(unittest.TestCase):
    def test_private_directory_is_owned_and_existing_content_is_never_overwritten(self):
        with tempfile.TemporaryDirectory() as tmp:
            target = Path(tmp)/'audit'
            one_click._provision_audit_directory(target, os.geteuid(), os.getegid())
            self.assertEqual(target.stat().st_mode & 0o777, 0o700)
            self.assertEqual(target.stat().st_uid, os.geteuid())
            (target/'evidence').write_text('retained')
            with self.assertRaises(FileExistsError):
                one_click._provision_audit_directory(target, os.geteuid(), os.getegid())
            self.assertEqual((target/'evidence').read_text(), 'retained')


if __name__ == '__main__':
    unittest.main()
