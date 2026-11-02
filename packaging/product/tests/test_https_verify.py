import hashlib
from http.server import BaseHTTPRequestHandler, HTTPServer
import json
from pathlib import Path
import shutil
import ssl
import sys
import tempfile
import threading
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import https_proxy
import https_verify


class Handler(BaseHTTPRequestHandler):
    posts = 0
    deny_operation = False
    deny_logout = False
    logged_out = False
    logout_count = 0
    csrf = 'A' * 43
    def log_message(self, *args):
        pass
    def do_POST(self):
        if self.path == '/api/v1/auth/logout':
            Handler.logout_count += 1
            if (Handler.deny_logout or self.headers.get('Cookie') != '__Secure-PowerCommSCADA-Session=test-secret'
                    or self.headers.get('X-CSRF-Token') != Handler.csrf or not self.headers.get('Origin')):
                self.send_error(403)
                return
            Handler.logged_out = True
            self.send_response(200)
            self.end_headers()
            self.wfile.write(json.dumps({'schemaVersion': '1', 'loggedOut': True}).encode())
            return
        Handler.logged_out = False
        Handler.posts += 1
        length = int(self.headers['Content-Length'])
        body = json.loads(self.rfile.read(length))
        if body.get('username') != 'admin':
            self.send_error(403)
            return
        self.send_response(200)
        self.send_header('Set-Cookie', '__Secure-PowerCommSCADA-Session=test-secret; Path=/api; Secure; HttpOnly; SameSite=Strict')
        self.send_header('Set-Cookie', '__Secure-PowerCommSCADA-Session=; Path=/api/v1; Secure; HttpOnly; Max-Age=0')
        self.end_headers()
        self.wfile.write(json.dumps({'user': {'userId': 'admin-id'}, 'authzVersion': '1', 'csrfToken': Handler.csrf}).encode())
    def do_GET(self):
        if Handler.logged_out or self.headers.get('Cookie') != '__Secure-PowerCommSCADA-Session=test-secret':
            self.send_error(401)
            return
        if self.path == '/api/v1/auth/me':
            data = {'user': {'userId': 'admin-id', 'username': 'admin', 'passwordChangeRequired': False}, 'authzVersion': '1'}
        elif self.path.startswith('/api/v1/web/business/operation?operationId=verify-'):
            if Handler.deny_operation:
                self.send_response(403)
                data = {'code': 'WEB_BUSINESS_DENIED'}
            else:
                self.send_response(404)
                data = {'code': 'WEB_BUSINESS_OPERATION_NOT_FOUND'}
            self.end_headers()
            self.wfile.write(json.dumps(data).encode())
            return
        elif self.path == '/api/v1/web/business':
            data = {'schemaVersion': '1', 'state': 'unconfigured', 'business': None, 'version': '0', 'writable': True}
        else:
            self.send_error(404)
            return
        self.send_response(200)
        self.end_headers()
        self.wfile.write(json.dumps(data).encode())


@unittest.skipUnless(shutil.which('openssl'), 'OpenSSL required')
class HttpsVerifierTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temp = tempfile.TemporaryDirectory()
        cls.info = https_proxy.prepare_https(Path(cls.temp.name) / 'proxy', '127.0.0.1')
        cls.server = HTTPServer(('127.0.0.1', 0), Handler)
        context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        context.load_cert_chain(cls.info['certificate'], cls.info['privateKey'])
        cls.server.socket = context.wrap_socket(cls.server.socket, server_side=True)
        cls.thread = threading.Thread(target=cls.server.serve_forever, daemon=True)
        cls.thread.start()

    @classmethod
    def tearDownClass(cls):
        cls.server.shutdown()
        cls.thread.join()
        cls.server.server_close()
        cls.temp.cleanup()

    def test_matching_pin_verifies_session_and_unconfigured_state(self):
        result = https_verify.verify_https('127.0.0.1', self.server.server_port, self.info['sha256'], expected_subject='admin-id', expected_authz_version='1')
        self.assertTrue(result['tlsPinVerified'])
        self.assertTrue(result['httpsLoginVerified'])
        self.assertEqual(result['businessState'], 'unconfigured')
        self.assertTrue(result['firstBusinessGrantVerified'])
        self.assertTrue(result['sessionLogoutVerified'])
        self.assertTrue(Handler.logged_out)
        self.assertFalse(result['browserLoginVerified'])
        self.assertFalse(result['websocketVerified'])
        self.assertNotIn('test-secret', json.dumps(result))

    def test_wrong_pin_sends_no_http_or_credentials(self):
        before = Handler.posts
        with self.assertRaises(https_verify.HttpsVerificationError):
            https_verify.verify_https('127.0.0.1', self.server.server_port, '00' * 32, expected_subject='admin-id', expected_authz_version='1')
        self.assertEqual(Handler.posts, before)

    def test_other_subject_or_authorization_version_is_rejected(self):
        count = Handler.logout_count
        for subject, version in (('other-id', '1'), ('admin-id', '2')):
            with self.subTest(subject=subject, version=version), self.assertRaises(https_verify.HttpsVerificationError):
                https_verify.verify_https('127.0.0.1', self.server.server_port, self.info['sha256'],
                                          expected_subject=subject, expected_authz_version=version)
        self.assertEqual(Handler.logout_count, count + 2)

    def test_business_grant_denial_is_rejected(self):
        Handler.deny_operation = True
        try:
            with self.assertRaises(https_verify.HttpsVerificationError):
                https_verify.verify_https('127.0.0.1', self.server.server_port, self.info['sha256'],
                                          expected_subject='admin-id', expected_authz_version='1')
        finally:
            Handler.deny_operation = False

    def test_logout_failure_is_reported_instead_of_success(self):
        Handler.deny_logout = True
        try:
            with self.assertRaisesRegex(https_verify.HttpsVerificationError, '会话退出失败'):
                https_verify.verify_https('127.0.0.1', self.server.server_port, self.info['sha256'],
                                          expected_subject='admin-id', expected_authz_version='1')
        finally:
            Handler.deny_logout = False


if __name__ == '__main__':
    unittest.main()
