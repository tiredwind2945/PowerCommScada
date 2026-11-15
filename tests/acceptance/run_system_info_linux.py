#!/usr/bin/env python3
"""Disposable MySQL + real Linux HTTP/UI trial; never touches an installed instance.

Build server, migrate-mysql and integration_mysql_system_info first. With
--hold, leave the trial open until <root>/finish exists, then stop its processes.
"""
import argparse
import http.cookiejar
import json
import os
from pathlib import Path
import secrets
import shutil
import signal
import socket
import subprocess
import tempfile
import time
import urllib.error
import urllib.request


def port():
    with socket.socket() as s:
        s.bind(('127.0.0.1', 0))
        return s.getsockname()[1]


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--build-dir', default='.build/linux', type=Path)
    parser.add_argument('--root', type=Path)
    parser.add_argument('--hold', action='store_true')
    args = parser.parse_args()
    build = args.build_dir.resolve()
    root = args.root.resolve() if args.root else Path(tempfile.mkdtemp(prefix='pc-system-info-'))
    root.mkdir(mode=0o700, parents=True, exist_ok=True)
    os.chmod(root, 0o700)
    if (root/'mysql').exists():
        raise RuntimeError('Trial directory already initialized')
    children = []
    mysql = None
    try:
        db = root/'mysql'
        db.mkdir()
        with (root/'initialize.log').open('wb') as log:
            subprocess.run(['mysqld', '--no-defaults', '--initialize-insecure', f'--datadir={db}'], stdout=log, stderr=log, check=True, timeout=120)
        db_port, http_port = port(), port()
        mysql_log = (root/'mysql-process.log').open('ab')
        mysql = subprocess.Popen(['mysqld', '--no-defaults', f'--datadir={db}', '--bind-address=127.0.0.1', f'--port={db_port}', '--mysqlx=0', f'--socket={root}/mysql.sock', f'--pid-file={root}/mysql.pid', f'--log-error={root}/mysql.log'], stdout=mysql_log, stderr=mysql_log)
        children.append(mysql)
        client = ['mysql', '--no-defaults', f'--socket={root}/mysql.sock', '-uroot']
        for _ in range(150):
            if mysql.poll() is not None:
                raise RuntimeError('Disposable MySQL failed')
            if subprocess.run(client+['-e','SELECT 1'], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL).returncode == 0:
                break
            time.sleep(.2)
        else:
            raise RuntimeError('MySQL startup timed out')
        database = 'powercommscada_system_info_review'
        subprocess.run(client+['-e',f'CREATE DATABASE {database} CHARACTER SET utf8mb4 COLLATE utf8mb4_0900_as_cs'], check=True)
        env = os.environ.copy()
        env.update(POWERCOMMSCADA_TEST_MYSQL_DATABASE=database, POWERCOMMSCADA_TEST_MYSQL_PORT=str(db_port), POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION='1')
        with (root/'mysql-tests.log').open('wb') as log:
            subprocess.run([build/'tests/integration/powercommscada_integration_mysql_system_info'], env=env, stdout=log, stderr=log, check=True, timeout=120)
        origin = f'http://127.0.0.1:{http_port}'
        (root/'data/scada/business-selection').mkdir(parents=True)
        (root/'logs').mkdir()
        env.update(SYSTEM_INFO_TEST_PASSWORD='System-Information-Review!2026', SYSTEM_INFO_TEST_PEPPER='p'*32, POWERCOMMSCADA_INSECURE_LAN_HTTP='1')
        config = {'schemaVersion':1, 'businessPresentation':'forward', 'businessSelection':{'directory':str(root/'data/scada/business-selection'),'instanceId':'system-info-trial'},
            'http':{'listenAddress':'127.0.0.1','port':http_port}, 'identity':{'enabled':True,'bootstrapDefaultAdministrator':True,'bootstrapInitialPasswordSecretRef':'env:SYSTEM_INFO_TEST_PASSWORD','allowedOrigins':[origin],
            'mysql':{'host':'127.0.0.1','port':db_port,'databaseName':database,'username':'root','allowEmptyPassword':True},'passwordPepperSecretRefs':{'identity.password.pepper.v1':'env:SYSTEM_INFO_TEST_PEPPER'}},'control':{'enabled':False},'forwardIngress':{'enabled':False},'auditJournal':{'directory':str(root/'logs'),'instanceId':'system-info-trial'}}
        (root/'server.json').write_text(json.dumps(config))
        server_log=(root/'server.log').open('ab')
        server=subprocess.Popen([build/'server/app/powercommscada-server','-c',root/'server.json'],env=env,stdout=server_log,stderr=server_log)
        children.append(server)
        def get(path, opener=None, data=None):
            request=urllib.request.Request(origin+path, data=json.dumps(data).encode() if data is not None else None, headers={'Accept':'application/json', **({'Content-Type':'application/json','Origin':origin} if data is not None else {})})
            try:
                with (opener.open if opener else urllib.request.urlopen)(request,timeout=10) as response:
                    return response.status, json.load(response), {k.lower():v for k,v in response.headers.items()}
            except urllib.error.HTTPError as error:
                return error.code, json.load(error), dict(error.headers)
        for _ in range(150):
            if server.poll() is not None:
                raise RuntimeError('SCADA trial failed; inspect server.log')
            try:
                status,_,_=get('/api/v1/health')
                if status==200:
                    break
            except OSError:
                pass
            time.sleep(.2)
        else:
            raise RuntimeError('SCADA trial startup timed out')
        assert get('/api/v1/system/info')[0]==401
        opener=urllib.request.build_opener(urllib.request.HTTPCookieProcessor(http.cookiejar.CookieJar()))
        status,login,_=get('/api/v1/auth/login',opener,{'schemaVersion':'1','username':'admin','password':env['SYSTEM_INFO_TEST_PASSWORD']})
        assert status==200, (status,login)
        status,context,_=get('/api/v1/web/context',opener)
        assert status==200 and context['systemInfoReadable'], (status,context)
        for _ in range(30):
            status,metrics,headers=get('/api/v1/system/metrics?window=15m',opener)
            if metrics.get('latest') and metrics['latest']['cpu']['usedPercent'] is not None:
                break
            time.sleep(.5)
        else:
            raise RuntimeError('Sampler did not produce two snapshots')
        assert status==200 and headers.get('cache-control')=='no-store', (status,headers)
        status,info,_=get('/api/v1/system/info',opener)
        assert status==200 and info['system']['kernel'] and int(info['memory']['totalBytes'])>0
        assert len(metrics['samples'])<=180 and metrics['latest']['processes']
        assert get('/api/v1/system/metrics?window=1m',opener)[0]==400
        before=len(metrics['samples'])
        for _ in range(5):
            assert get('/api/v1/system/metrics?window=5m',opener)[0]==200
        status,metrics,_=get('/api/v1/system/metrics?window=15m',opener)
        assert len(metrics['samples'])<=before+1
        # Resource evidence is readable; no cookie, token or password is saved.
        (root/'info.json').write_text(json.dumps(info,ensure_ascii=False,indent=2))
        (root/'metrics.json').write_text(json.dumps(metrics,ensure_ascii=False,indent=2))
        summary={'origin':origin,'root':str(root),'serverPid':server.pid,'mysqlPid':mysql.pid,'httpChecks':8,'samples':len(metrics['samples']),'processes':len(metrics['latest']['processes'])}
        (root/'ready.json').write_text(json.dumps(summary))
        print(json.dumps(summary),flush=True)
        if args.hold:
            while not (root/'finish').exists():
                if any(p.poll() is not None for p in children):
                    raise RuntimeError('Trial process stopped unexpectedly')
                switch=root/'switch-business'
                if switch.exists():
                    business=switch.read_text().strip()
                    if business not in ('forward','auxiliary','central'):
                        raise RuntimeError('Invalid trial business')
                    server.terminate()
                    server.wait(timeout=20)
                    children.remove(server)
                    config['businessPresentation']=business
                    (root/'server.json').write_text(json.dumps(config))
                    server=subprocess.Popen([build/'server/app/powercommscada-server','-c',root/'server.json'],env=env,stdout=server_log,stderr=server_log)
                    children.append(server)
                    switch.unlink()
                    print(json.dumps({'business':business,'serverPid':server.pid}),flush=True)
                time.sleep(.25)
    finally:
        for child in reversed(children):
            if child.poll() is None:
                if child is mysql:
                    subprocess.run(['mysqladmin','--no-defaults',f'--socket={root}/mysql.sock','-uroot','shutdown'], check=True, timeout=20)
                else:
                    child.terminate()
                try:
                    child.wait(timeout=20)
                except subprocess.TimeoutExpired:
                    child.kill()
                    child.wait(timeout=5)
        # Only the disposable database is removed; evidence and logs remain.
        if (root/'mysql').exists():
            shutil.rmtree(root/'mysql')


if __name__=='__main__':
    main()
