#!/usr/bin/env python3
"""Verify fixed-business route composition against disposable MySQL and Qt HTTP."""
import argparse
import http.cookiejar as cookiejar
import json
import os
from pathlib import Path
import secrets
import shutil
import socket
import subprocess
import tempfile
import time
import urllib.error
import urllib.request


def free_port():
    with socket.socket() as sock:
        sock.bind(('127.0.0.1', 0))
        return sock.getsockname()[1]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--build-dir', type=Path, required=True)
    parser.add_argument('--evidence', type=Path, required=True)
    args = parser.parse_args()
    build, out = args.build_dir.resolve(), args.evidence.resolve()
    out.mkdir(parents=True, exist_ok=True)
    root = Path(tempfile.mkdtemp(prefix='pc-monitoring-routes-'))
    mysql = server = None
    cases = []
    try:
        data = root/'mysql'
        data.mkdir()
        with (out/'mysql-initialize.log').open('wb') as log:
            subprocess.run(['mysqld', '--no-defaults', '--initialize-insecure', f'--datadir={data}'], stdout=log, stderr=log, check=True, timeout=120)
        db_port, http_port = free_port(), free_port()
        mysql = subprocess.Popen(['mysqld', '--no-defaults', f'--datadir={data}', '--bind-address=127.0.0.1', f'--port={db_port}', '--mysqlx=0', f'--socket={root}/mysql.sock', f'--pid-file={root}/mysql.pid', f'--log-error={root}/mysql.log'], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        client = ['mysql', '--no-defaults', f'--socket={root}/mysql.sock', '-uroot', '--batch', '--skip-column-names']
        for _ in range(150):
            if mysql.poll() is not None:
                raise RuntimeError('Disposable MySQL exited')
            if subprocess.run(client, input='SELECT 1', text=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL).returncode == 0:
                break
            time.sleep(.2)
        else:
            raise RuntimeError('Disposable MySQL timed out')
        db_password = secrets.token_hex(24)
        subprocess.run(client, input=f"CREATE DATABASE powercommscada CHARACTER SET utf8mb4 COLLATE utf8mb4_0900_as_cs; CREATE USER 'powercommscada_app'@'127.0.0.1' IDENTIFIED BY '{db_password}'; GRANT ALL ON powercommscada.* TO 'powercommscada_app'@'127.0.0.1';", text=True, check=True)
        env = {**os.environ, 'MONITORING_TRIAL_PASSWORD': secrets.token_urlsafe(28), 'MONITORING_TRIAL_PEPPER': secrets.token_hex(32), 'POWERCOMMSCADA_MYSQL_PASSWORD': db_password, 'POWERCOMMSCADA_INSECURE_LAN_HTTP': '1'}
        with (out/'migration.log').open('wb') as log:
            subprocess.run([build/'server/tools/migrate-mysql/powercommscada-migrate-mysql', '--port', str(db_port), '--backup-confirmed'], env=env, stdout=log, stderr=log, check=True, timeout=120)
        origin = f'http://127.0.0.1:{http_port}'

        def http(path, opener, method='GET', body=None, csrf=None):
            headers = {'Accept': 'application/json', 'Origin': origin}
            if body is not None:
                headers['Content-Type'] = 'application/json'
            if csrf:
                headers['X-CSRF-Token'] = csrf
            request = urllib.request.Request(origin+path, method=method, data=None if body is None else json.dumps(body).encode(), headers=headers)
            try:
                with opener.open(request, timeout=10) as response:
                    return response.status, json.load(response)
            except urllib.error.HTTPError as error:
                raw = error.read()
                try:
                    value = json.loads(raw)
                except ValueError:
                    value = {}
                return error.code, value

        generic = [('GET', '/api/v1/screens/draft'), ('PUT', '/api/v1/screens/draft'), ('GET', '/api/v1/screens/published'), ('GET', '/api/v1/screens/points'), ('GET', '/api/v1/screens/batch'), ('POST', '/api/v1/screens/batch')]
        locations = [('GET', '/api/v1/auxiliary/locations/draft'), ('PUT', '/api/v1/auxiliary/locations/draft'), ('GET', '/api/v1/auxiliary/locations/published'), ('GET', '/api/v1/auxiliary/locations/points')]
        for business in ['auxiliary', 'central', 'forward']:
            logs = root/business
            logs.mkdir(mode=0o700)
            config = {'schemaVersion': 1, 'businessPresentation': business, 'http': {'listenAddress': '127.0.0.1', 'port': http_port}, 'auditJournal': {'directory': str(logs), 'instanceId': 'monitoring-route-trial'}, 'identity': {'enabled': True, 'bootstrapDefaultAdministrator': True, 'bootstrapInitialPasswordSecretRef': 'env:MONITORING_TRIAL_PASSWORD', 'allowedOrigins': [origin], 'mysql': {'host': '127.0.0.1', 'port': db_port, 'databaseName': 'powercommscada', 'username': 'powercommscada_app', 'passwordSecretRef': 'env:POWERCOMMSCADA_MYSQL_PASSWORD'}, 'passwordPepperSecretRefs': {'identity.password.pepper.v1': 'env:MONITORING_TRIAL_PEPPER'}}, 'control': {'enabled': False}}
            config_path = root/'server.json'
            config_path.write_text(json.dumps(config))
            with (out/f'{business}-server.log').open('wb') as log:
                server = subprocess.Popen([build/'server/app/powercommscada-server', '-c', config_path], env=env, stdout=log, stderr=log)
            opener = urllib.request.build_opener(urllib.request.ProxyHandler({}), urllib.request.HTTPCookieProcessor(cookiejar.CookieJar()))
            for _ in range(150):
                if server.poll() is not None:
                    raise RuntimeError(f'{business} server exited; inspect evidence')
                try:
                    status, health = http('/api/v1/health', opener)
                    if status == 200:
                        break
                except OSError:
                    pass
                time.sleep(.2)
            else:
                raise RuntimeError('Qt HTTP readiness timed out')
            status, login = http('/api/v1/auth/login', opener, 'POST', {'schemaVersion': '1', 'username': 'admin', 'password': env['MONITORING_TRIAL_PASSWORD']})
            assert status == 200, (business, status, login)
            status, context = http('/api/v1/web/context', opener)
            assert status == 200, (business, status)
            assert ('screens' in context['modules']) == (business == 'central'), context
            routes = {}
            for method, path in generic+locations:
                status, _ = http(path, opener, method, {} if method in ['PUT', 'POST'] else None, login['csrfToken'])
                routes[f'{method} {path}'] = status
                enabled = business == ('central' if path.startswith('/api/v1/screens/') else 'auxiliary')
                assert (status != 404) == enabled, (business, method, path, status)
            # A rejected upgrade distinguishes a registered WebSocket route
            # from a missing route without creating a running subscription.
            with socket.create_connection(('127.0.0.1', http_port), timeout=10) as connection:
                connection.sendall((f'GET /api/v1/screens/subscribe?projectId=p&screenId=s&revisionId=r&rowVersion=1 HTTP/1.1\r\nHost: 127.0.0.1:{http_port}\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\nSec-WebSocket-Version: 13\r\nOrigin: http://untrusted.invalid\r\n\r\n').encode())
                upgrade_reply = connection.recv(4096)
                websocket_status = int(upgrade_reply.split(b' ', 2)[1]) if upgrade_reply else None
            routes['UPGRADE /api/v1/screens/subscribe'] = websocket_status
            assert websocket_status == 403 if business == 'central' else websocket_status in [None, 404], (business, websocket_status)
            cases.append({'business': business, 'modules': context['modules'], 'routes': routes, 'health': health['status']})
            server.terminate()
            server.wait(timeout=45)
            server = None
        (out/'routes.json').write_text(json.dumps({'passed': True, 'cases': cases}, ensure_ascii=False, indent=2)+'\n')
        print('PASS: three fixed businesses, authenticated Qt HTTP, generic graphics and auxiliary locations isolated')
    finally:
        if server is not None and server.poll() is None:
            server.terminate()
            server.wait(timeout=45)
        if mysql is not None and mysql.poll() is None:
            # The distro MySQL profile can reject signals from an unconfined
            # parent; normal shutdown uses only this trial's private socket.
            subprocess.run(['mysqladmin', '--no-defaults', f'--socket={root}/mysql.sock', '-uroot', 'shutdown'], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, check=True, timeout=45)
            mysql.wait(timeout=45)
        if (root/'mysql.log').exists():
            shutil.copyfile(root/'mysql.log', out/'mysql-runtime.log')
        shutil.rmtree(root)


if __name__ == '__main__':
    main()
