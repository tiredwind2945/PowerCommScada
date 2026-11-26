import http.cookiejar
import json
import socket
from pathlib import Path
from urllib.error import HTTPError
from urllib.request import build_opener, ProxyHandler, HTTPCookieProcessor, Request

origin = 'http://127.0.0.1:18080'
opener = build_opener(ProxyHandler({}), HTTPCookieProcessor(http.cookiejar.CookieJar()))


def request(path, method='GET', body=None, csrf=None):
    headers = {'Accept': 'application/json', 'Origin': origin}
    if body is not None:
        headers['Content-Type'] = 'application/json'
    if csrf:
        headers['X-CSRF-Token'] = csrf
    req = Request(origin + path, method=method, headers=headers,
                  data=None if body is None else json.dumps(body).encode())
    try:
        response = opener.open(req, timeout=15)
    except HTTPError as error:
        response = error
    with response:
        raw = response.read()
        try:
            payload = json.loads(raw)
        except ValueError:
            payload = None
        return response.code, payload


status, session = request('/api/v1/auth/login', 'POST',
                          {'schemaVersion': '1', 'username': 'admin', 'password': 'admin123'})
assert status == 200, status
try:
    status, context = request('/api/v1/web/context')
    assert status == 200, status
    status, business = request('/api/v1/web/business')
    assert status == 200 and business['business'] == 'auxiliary', (status, business)
    assert 'screens' not in context['modules'] and 'equipment' in context['modules']
    routes = {}
    for method, suffix in [('GET', 'draft'), ('PUT', 'draft'), ('GET', 'published'),
                           ('GET', 'points'), ('GET', 'batch'), ('POST', 'batch')]:
        path = '/api/v1/screens/' + suffix
        status, _ = request(path, method, {} if method in ['PUT', 'POST'] else None,
                            session['csrfToken'])
        routes[method + ' ' + path] = status
        assert status == 404, (method, path, status)
    for suffix in ['draft', 'published', 'points']:
        path = '/api/v1/auxiliary/locations/' + suffix
        status, _ = request(path)
        routes['GET ' + path] = status
        assert status == 400, (path, status)
    with socket.create_connection(('127.0.0.1', 18080), timeout=10) as connection:
        connection.sendall((
            'GET /api/v1/screens/subscribe?projectId=p&screenId=s&revisionId=r&rowVersion=1 HTTP/1.1\r\n'
            'Host: 127.0.0.1:18080\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n'
            'Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\nSec-WebSocket-Version: 13\r\n'
            'Origin: http://untrusted.invalid\r\n\r\n').encode())
        raw = connection.recv(2048)
    assert raw == b'', raw[:100]
    result = {'passed': True, 'business': business['business'], 'modules': context['modules'],
              'routes': routes, 'genericWebSocketClosed': True,
              'locationWriteAttempted': False, 'projectWriteAttempted': False}
finally:
    status, _ = request('/api/v1/auth/logout', 'POST', csrf=session['csrfToken'])
    assert status == 200, status
Path(__file__).with_name('routes.json').write_text(json.dumps(result, indent=2) + '\n')
print(json.dumps(result))
