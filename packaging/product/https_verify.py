"""Verify a local HTTPS endpoint using a previously obtained certificate pin.

No credential is sent until the TLS certificate's SHA-256 matches the pin on
that connection. Browser trust, browser login and WebSocket remain separate
checks; this verifier deliberately does not change the system trust store.
"""
from __future__ import annotations

import hashlib
import hmac
import http.client
from http.cookies import SimpleCookie
import ipaddress
import json
import re
import secrets
import socket
import ssl

import https_proxy


class HttpsVerificationError(RuntimeError):
    pass


def _request(host: str, authority: str, connect_host: str, port: int,
             expected: bytes, method: str, path: str,
             headers: dict[str, str], body: bytes | None, timeout: float, expected_status: int = 200):
    # Disable CA verification solely here: the exact certificate pin is checked
    # immediately after handshake and before constructing any HTTP request.
    context = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
    context.check_hostname = False
    context.verify_mode = ssl.CERT_NONE
    context.minimum_version = ssl.TLSVersion.TLSv1_2
    connection = http.client.HTTPSConnection(connect_host, port, context=context, timeout=timeout)
    try:
        # For literal IPs prove the address is local before connecting to it.
        if connect_host != '127.0.0.1':
            family = socket.AF_INET6 if ':' in connect_host else socket.AF_INET
            probe = socket.socket(family, socket.SOCK_STREAM)
            try:
                probe.bind((connect_host, 0))
            finally:
                probe.close()
        raw = socket.create_connection((connect_host, port), timeout=timeout)
        try:
            wrapped = context.wrap_socket(raw, server_hostname=host)
        except BaseException:
            raw.close()
            raise
        connection.sock = wrapped
        peer = wrapped.getpeercert(binary_form=True)
        if not peer or not hmac.compare_digest(hashlib.sha256(peer).digest(), expected):
            raise HttpsVerificationError('HTTPS 证书指纹不匹配，未发送请求')
        connection.request(method, path, body=body, headers={'Host': authority, **headers})
        response = connection.getresponse()
        data = response.read(256 * 1024 + 1)
        if len(data) > 256 * 1024:
            raise HttpsVerificationError('HTTPS 响应超出大小限制')
        if response.status != expected_status:
            raise HttpsVerificationError('HTTPS 入口返回非成功状态')
        return response.getheaders(), data
    except HttpsVerificationError:
        raise
    except (OSError, ValueError, http.client.HTTPException, ssl.SSLError) as exc:
        raise HttpsVerificationError('无法验证本机 HTTPS 入口') from exc
    finally:
        connection.close()


def verify_https(host: str, port: int, certificate_sha256: str, *,
                 expected_subject: str, expected_authz_version: str,
                 timeout: float = 10.0) -> dict[str, object]:
    """Check pinned TLS, admin login, session and unconfigured business state.

    DNS endpoints are checked through the local IPv4 listener; literal IP
    endpoints are checked at that address only after confirming it is local.
    Uses the documented review account. Never returns secrets or cookies.
    """
    host, authority_host, kind = https_proxy._host(host)
    port = https_proxy._port(port)
    compact = certificate_sha256.replace(':', '') if isinstance(certificate_sha256, str) else ''
    if (not re.fullmatch(r'[0-9a-fA-F]{64}', compact) or not 0 < timeout <= 60
            or not isinstance(expected_subject, str) or not expected_subject
            or not isinstance(expected_authz_version, str) or not expected_authz_version):
        raise HttpsVerificationError('证书指纹、预期身份、授权版本或超时无效')
    expected = bytes.fromhex(compact)
    authority = f'{authority_host}:{port}' if port != 443 else authority_host
    origin = f'https://{authority}'
    connect_host = str(ipaddress.ip_address(host)) if kind == 'IP' else '127.0.0.1'
    login_body = json.dumps({'schemaVersion': '1', 'username': 'admin', 'password': 'admin123'}).encode('utf-8')
    headers, data = _request(host, authority, connect_host, port, expected, 'POST', '/api/v1/auth/login',
                             {'Origin': origin, 'Content-Type': 'application/json'}, login_body, timeout)
    cookie = None
    csrf = None
    try:
        matches = []
        for key, value in headers:
            if key.lower() != 'set-cookie':
                continue
            cookies = SimpleCookie()
            cookies.load(value)
            candidate = cookies.get('__Secure-PowerCommSCADA-Session')
            if candidate and candidate['path'] == '/api' and candidate.value:
                matches.append(candidate)
        if (len(matches) != 1 or not matches[0]['secure'] or not matches[0]['httponly']):
            raise HttpsVerificationError('HTTPS 登录会话 Cookie 不符合要求')
        cookie = matches[0].key + '=' + matches[0].value
        login = json.loads(data)
        csrf = login.get('csrfToken')
        if not isinstance(csrf, str) or not re.fullmatch(r'[A-Za-z0-9_-]{43}', csrf):
            raise HttpsVerificationError('HTTPS 会话缺少有效 CSRF，无法确认退出')
        _, data = _request(host, authority, connect_host, port, expected, 'GET', '/api/v1/auth/me',
                           {'Cookie': cookie}, None, timeout)
        me = json.loads(data)
        user = me.get('user', {})
        if (user.get('username') != 'admin' or user.get('passwordChangeRequired') is not False
                or user.get('userId') != expected_subject
                or login.get('user', {}).get('userId') != expected_subject
                or me.get('authzVersion') != expected_authz_version
                or login.get('authzVersion') != expected_authz_version):
            raise HttpsVerificationError('HTTPS 管理员身份或授权版本不一致')
        _, data = _request(host, authority, connect_host, port, expected, 'GET', '/api/v1/web/business',
                           {'Cookie': cookie}, None, timeout)
        business = json.loads(data)
        if (business.get('schemaVersion') != '1' or business.get('state') != 'unconfigured'
                or business.get('business') is not None or business.get('version') != '0'
                or business.get('writable') is not True):
            raise HttpsVerificationError('HTTPS 业务状态不是新建未配置状态')
        operation_id = 'verify-' + secrets.token_hex(16)
        _, data = _request(host, authority, connect_host, port, expected, 'GET',
                           '/api/v1/web/business/operation?operationId=' + operation_id,
                           {'Cookie': cookie}, None, timeout, expected_status=404)
        operation = json.loads(data)
        if operation.get('code') != 'WEB_BUSINESS_OPERATION_NOT_FOUND':
            raise HttpsVerificationError('首次业务授权无法通过只读核验')
    except (ValueError, TypeError, AttributeError, KeyError) as exc:
        raise HttpsVerificationError('HTTPS 响应无法核验') from exc
    finally:
        if cookie:
            if not csrf:
                raise HttpsVerificationError('临时 HTTPS 会话无法退出；会话状态未知')
            try:
                _, logout_data = _request(host, authority, connect_host, port, expected,
                                          'POST', '/api/v1/auth/logout',
                                          {'Cookie': cookie, 'Origin': origin, 'X-CSRF-Token': csrf},
                                          None, timeout)
                logout = json.loads(logout_data)
                if logout.get('schemaVersion') != '1' or logout.get('loggedOut') is not True:
                    raise HttpsVerificationError('退出响应无法核验')
                _request(host, authority, connect_host, port, expected, 'GET', '/api/v1/auth/me',
                         {'Cookie': cookie}, None, timeout, expected_status=401)
            except (HttpsVerificationError, ValueError, TypeError, AttributeError) as exc:
                raise HttpsVerificationError('临时 HTTPS 会话退出失败或结果未知') from exc
    return {'tlsPinVerified': True, 'httpsLoginVerified': True, 'sessionVerified': True,
            'businessState': 'unconfigured', 'firstBusinessGrantVerified': True, 'sessionLogoutVerified': True,
            'browserLoginVerified': False,
            'websocketVerified': False, 'certificateTrustInstalled': False}
