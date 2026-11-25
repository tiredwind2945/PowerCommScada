#!/usr/bin/env python3
"""Disposable real HTTP/SQLite checks of selection before platform dependencies."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import fcntl
import http.client
import json
import os
from pathlib import Path
import re
import signal
import socket
import sqlite3
import subprocess
import tempfile
import time
import unittest
import uuid

PARSER = argparse.ArgumentParser()
PARSER.add_argument('--binary', type=Path, required=True)
ARGS, REMAINING = PARSER.parse_known_args()
BINARY = ARGS.binary.resolve()


class InstanceEntryTests(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory(prefix='pc-instance-entry-')
        self.directory = Path(self.temporary.name)/'data'
        self.directory.mkdir(mode=0o700)
        with socket.socket() as probe:
            probe.bind(('127.0.0.1', 0)); self.port = probe.getsockname()[1]
        self.origin = f'http://127.0.0.1:{self.port}'
        self.command = [str(BINARY), '--instance', '--data-dir', str(self.directory), '--origin', self.origin,
                        '--port', str(self.port), '--scada-config', str(self.directory/'platform.json')]
        self.log_path = Path(self.temporary.name)/'test.log'
        self.log = self.log_path.open('wb')
        self.process = None
        self.env = {**os.environ, 'POWERCOMMSCADA_INSECURE_LAN_HTTP':'1'}
        # Invalid optional credentials must never prevent setup or local forwarding.
        self.env['POWERCOMMSCADA_MYSQL_PASSWORD'] = ''
        subprocess.run([*self.command, '--initialize-instance', '--initialize-only'], env=self.env, check=True,
                       stdout=self.log, stderr=self.log, timeout=10)

    def tearDown(self):
        self.stop(); self.log.close(); self.temporary.cleanup()

    def stop(self):
        if self.process and self.process.poll() is None:
            self.process.send_signal(signal.SIGTERM)
            try: self.process.wait(timeout=15)
            except subprocess.TimeoutExpired:
                self.process.kill(); self.process.wait(timeout=5)

    def request(self, method, path, body=None, headers=None):
        connection = http.client.HTTPConnection('127.0.0.1', self.port, timeout=10)
        data = json.dumps(body).encode() if body is not None else None
        connection.request(method, path, data, headers or {})
        response = connection.getresponse(); result = response.status, response.getheaders(), response.read()
        connection.close(); return result

    def wait(self, predicate):
        deadline = time.monotonic()+20
        while time.monotonic() < deadline:
            try:
                result = predicate()
                if result: return result
            except (OSError, http.client.HTTPException): pass
            if self.process and self.process.poll() is not None:
                self.fail(self.log_path.read_text()[-2500:])
            time.sleep(.05)
        self.fail('instance did not reach expected state: '+self.log_path.read_text()[-2500:])

    def start(self):
        self.process = subprocess.Popen(self.command, env=self.env, stdout=self.log, stderr=self.log)
        return self.wait(lambda: self.request('GET', '/')[0] == 200)

    def setup_headers(self):
        status, _, html = self.request('GET', '/')
        self.assertEqual(status, 200)
        token = re.search(rb'name="powercomm-instance-token" content="([0-9a-f]+)"', html).group(1).decode()
        return {'Origin':self.origin, 'Content-Type':'application/json', 'X-Instance-Token':token}

    def select(self, business, headers=None, operation=None):
        return self.request('POST', '/api/v1/instance/business',
                            {'schemaVersion':'1','business':business,'expectedVersion':'0','operationId':operation or str(uuid.uuid4())},
                            headers or self.setup_headers())

    def state(self):
        status, _, raw = self.request('GET', '/api/v1/instance')
        return json.loads(raw) if status == 200 else {}

    def failed(self):
        state = self.state(); return state if state.get('phase') == 'failed' else None

    def test_unselected_needs_no_platform_configuration_or_identity(self):
        self.start()
        self.assertEqual(self.state()['business'], None)
        self.assertEqual(self.request('POST', '/api/v1/auth/login', {})[0], 404)
        self.assertFalse((self.directory/'platform.json').exists())
        self.assertFalse((self.directory/'forward-config.sqlite').exists())
        self.assertNotRegex(Path(f'/proc/{self.process.pid}/maps').read_text().lower(), 'mysql|mariadb')
        self.assertEqual(Path(f'/proc/{self.process.pid}/task/{self.process.pid}/children').read_text().strip(), '')

    def test_selection_authority_conflicts_and_atomic_receipt(self):
        self.start(); headers = self.setup_headers()
        self.assertEqual(self.select('auxiliary', {**headers,'Origin':'http://untrusted.example'})[0], 403)
        self.assertEqual(self.select('auxiliary', {**headers,'X-Instance-Token':'wrong'})[0], 403)
        self.assertEqual(self.select('unknown', headers)[0], 400)
        self.assertEqual(self.select('auxiliary', headers, 'not an operation id')[0], 400)
        operation = str(uuid.uuid4())
        with ThreadPoolExecutor(max_workers=2) as pool:
            replies = list(pool.map(lambda _: self.select('auxiliary', headers, operation), range(2)))
        self.assertEqual([r[0] for r in replies], [200, 200])
        value = self.wait(self.failed)
        self.assertEqual(value['business'], 'auxiliary')
        self.assertEqual(value['code'], 'MYSQL_CONFIGURATION_REQUIRED')
        self.assertEqual(self.select('central', operation=str(uuid.uuid4()))[0], 409)
        with sqlite3.connect(self.directory/'instance.sqlite') as db:
            self.assertEqual(db.execute('SELECT COUNT(*) FROM operations').fetchone()[0], 1)
            self.assertEqual(db.execute('SELECT COUNT(*) FROM audit').fetchone()[0], 1)
        self.stop(); self.start()
        self.assertEqual(self.wait(self.failed)['operationId'], operation)

    def test_both_platform_businesses_probe_mysql_only_after_selection(self):
        config = {'schemaVersion':1, 'identity':{'enabled':True, 'mysql':{'host':'127.0.0.1', 'port':1}}}
        (self.directory/'platform.json').write_text(json.dumps(config))
        self.start()
        self.assertIsNone(self.state()['business'])
        self.assertEqual(self.select('central')[0], 200)
        state = self.wait(self.failed)
        self.assertEqual(state['business'], 'central')
        self.assertIn(state['code'], ['MYSQL_DRIVER_UNAVAILABLE','LOCAL_MYSQL_UNAVAILABLE'])
        self.assertEqual(self.request('POST', '/api/v1/auth/login', {})[0], 404)

    def test_selected_platform_reports_missing_credentials_before_authentication_start(self):
        with socket.socket() as mysql:
            mysql.bind(('127.0.0.1',0));mysql.listen(2)
            (self.directory/'platform.json').write_text(json.dumps({'schemaVersion':1,'identity':{'enabled':True,
                'mysql':{'host':'127.0.0.1','port':mysql.getsockname()[1],'databaseName':'powercommscada','username':'powercommscada_app','passwordSecretRef':'env:POWERCOMMSCADA_MYSQL_PASSWORD'},
                'passwordPepperSecretRefs':{'identity.password.pepper.v1':'env:POWERCOMM_TEST_MISSING_PEPPER'}}}))
            self.start();self.assertIsNone(self.state()['business']);self.assertEqual(self.select('auxiliary')[0],200)
            state=self.wait(self.failed);self.assertEqual(state['code'],'MYSQL_CREDENTIALS_REQUIRED')
            self.assertEqual(self.request('POST','/api/v1/auth/login',{})[0],404)
            self.assertEqual(Path(f'/proc/{self.process.pid}/task/{self.process.pid}/children').read_text().strip(),'')

    def test_forward_sqlite_draft_publish_and_restart_without_mysql(self):
        self.start(); self.assertEqual(self.select('forward')[0], 200)
        self.wait(lambda: self.request('GET','/api/v1/web/business')[0] == 200)
        status, headers, raw = self.request('POST','/api/v1/auth/login',
            {'schemaVersion':'1','username':'admin','password':'admin123'}, {'Origin':self.origin,'Content-Type':'application/json'})
        self.assertEqual(status,200,raw)
        cookie = next(value.split(';',1)[0] for name,value in headers if name.lower()=='set-cookie' and value.split(';',1)[0].split('=',1)[1])
        auth = {'Origin':self.origin,'Content-Type':'application/json','Cookie':cookie,'X-CSRF-Token':json.loads(raw)['csrfToken']}
        endpoint = '/api/forward-local/v1/'
        configuration = {'schemaVersion':1,'channels':[],'points':[],'destinations':[],'mappings':[]}
        draft = str(uuid.uuid4())
        status,_,raw = self.request('POST',endpoint+'draft',{'schemaVersion':1,'draftId':draft,'expectedGeneration':'0','configuration':configuration},auth)
        self.assertEqual(status,200,raw)
        status,_,raw = self.request('POST',endpoint+'publish',{'schemaVersion':1,'draftId':draft},auth)
        self.assertEqual(status,200,raw)
        self.assertEqual(json.loads(raw)['draft']['state'],'published')
        children = Path(f'/proc/{self.process.pid}/task/{self.process.pid}/children').read_text().split()
        self.assertEqual(len(children),2)
        for pid in [str(self.process.pid),*children]:
            self.assertNotRegex(Path(f'/proc/{pid}/maps').read_text().lower(),'mysql|mariadb')
        self.assertFalse((self.directory/'selected-server.json').exists())
        management=next(int(pid) for pid in children if b'--forward-local' in Path(f'/proc/{pid}/cmdline').read_bytes())
        execution=next(int(pid) for pid in children if int(pid)!=management)
        os.kill(management,signal.SIGKILL)
        self.wait(self.failed)
        self.assertTrue(Path(f'/proc/{execution}').exists(),'management failure must preserve acquisition execution')
        status,_,raw=self.request('POST','/api/v1/instance/start',{'schemaVersion':'1'},self.setup_headers())
        self.assertEqual(status,200,raw)
        self.wait(lambda:self.request('GET','/api/v1/web/business')[0]==200)
        children=Path(f'/proc/{self.process.pid}/task/{self.process.pid}/children').read_text().split()
        self.assertIn(str(execution),children,'retry must reuse the original acquisition process')
        self.stop(); self.start()
        self.wait(lambda: self.request('GET','/api/v1/web/business')[0] == 200)
        with sqlite3.connect(self.directory/'instance.sqlite') as db:
            self.assertEqual(db.execute('SELECT business,version FROM instance').fetchone(),('forward',1))
        self.assertFalse((self.directory/'platform.json').exists())

    def business(self, expected=None):
        status,_,raw=self.request('GET','/api/v1/web/business')
        if status!=200:return None
        value=json.loads(raw)
        return value if value.get('runtimeReady') is True and (not expected or value['version']==expected) else None

    def login(self):
        status,headers,raw=self.request('POST','/api/v1/auth/login',
            {'schemaVersion':'1','username':'admin','password':'admin123'},{'Origin':self.origin,'Content-Type':'application/json'})
        self.assertEqual(status,200,raw)
        cookie=next(value.split(';',1)[0] for name,value in headers if name.lower()=='set-cookie' and value.split(';',1)[0].split('=',1)[1])
        return {'Origin':self.origin,'Content-Type':'application/json','Cookie':cookie,'X-CSRF-Token':json.loads(raw)['csrfToken']}

    def reselect(self, auth, business='auxiliary', version='1', operation=None):
        return self.request('POST','/api/v1/web/business/reselect',
            {'schemaVersion':'1','business':business,'expectedVersion':version,'operationId':operation or str(uuid.uuid4())},auth)

    def start_forward(self):
        self.start();self.assertEqual(self.select('forward')[0],200)
        return self.wait(lambda:self.business('1'))

    def test_reselection_requires_live_identity_origin_and_csrf(self):
        self.assertTrue(self.start_forward()['reselectable']);auth=self.login()
        self.assertEqual(self.reselect({'Origin':self.origin,'Content-Type':'application/json'})[0],401)
        self.assertEqual(self.reselect({**auth,'Origin':'http://untrusted.example'})[0],403)
        self.assertEqual(self.reselect({**auth,'X-CSRF-Token':'wrong'})[0],403)
        self.assertEqual(self.request('POST','/api/v1/auth/logout',None,auth)[0],200)
        self.assertEqual(self.reselect(auth)[0],401)
        self.assertTrue(self.business('1')['reselectable'])

    def test_failed_target_rolls_back_with_monotonic_receipt_and_survives_restart(self):
        self.start_forward();auth=self.login();operation=str(uuid.uuid4())
        status,_,raw=self.reselect(auth,operation=operation);self.assertEqual(status,200,raw)
        receipt=json.loads(raw);self.assertEqual(receipt['version'],'2');self.assertFalse(receipt['runtimeReady'])
        value=self.wait(lambda:self.business('3'))
        self.assertEqual(value['business'],'forward');self.assertTrue(value['reselectable'])
        self.assertEqual(value['operationStatus'],'failed');self.assertEqual(value['operationId'],operation)
        self.assertEqual(value['operationVersion'],'2');self.assertEqual(value['operationCode'],'MYSQL_CONFIGURATION_REQUIRED')
        with sqlite3.connect(self.directory/'instance.sqlite') as db:
            self.assertEqual(db.execute('SELECT COUNT(*) FROM operations').fetchone()[0],2)
            self.assertEqual(db.execute('SELECT COUNT(*) FROM audit').fetchone()[0],3)
        self.stop();self.start();self.assertEqual(self.wait(lambda:self.business('3'))['business'],'forward')
        children=Path(f'/proc/{self.process.pid}/task/{self.process.pid}/children').read_text().split()
        for pid in [str(self.process.pid),*children]:self.assertNotRegex(Path(f'/proc/{pid}/maps').read_text().lower(),'mysql|mariadb')

    def test_configuration_and_reselection_are_mutually_exclusive_and_empty_draft_locks(self):
        self.start_forward();auth=self.login()
        with (self.directory/'configuration.lock').open('r+') as lock:
            fcntl.flock(lock,fcntl.LOCK_SH|fcntl.LOCK_NB)
            self.assertEqual(self.reselect(auth)[0],503)
            fcntl.flock(lock,fcntl.LOCK_UN);fcntl.flock(lock,fcntl.LOCK_EX|fcntl.LOCK_NB)
            self.assertEqual(self.request('POST','/api/forward-local/v1/draft',{},auth)[0],503)
        self.assertEqual(self.business('1')['version'],'1')
        config={'schemaVersion':1,'channels':[],'points':[],'destinations':[],'mappings':[]}
        status,_,raw=self.request('POST','/api/forward-local/v1/draft',{'schemaVersion':1,'draftId':str(uuid.uuid4()),'expectedGeneration':'0','configuration':config},auth)
        self.assertEqual(status,200,raw);self.assertFalse(self.business('1')['reselectable'])
        status,_,raw=self.reselect(auth);self.assertEqual(status,409,raw);self.assertEqual(json.loads(raw)['code'],'WEB_BUSINESS_CONFIGURED')
        self.stop();self.start();self.assertFalse(self.wait(lambda:self.business('1'))['reselectable'])
        self.assertEqual(self.reselect(self.login())[0],409)

    def test_upgrades_v1_control_repository_preserving_identity_and_receipt(self):
        # Reconstruct the exact old control schema, retaining initialized values.
        with sqlite3.connect(self.directory/'instance.sqlite') as db:
            db.execute("ALTER TABLE instance RENAME TO instance_v2")
            db.execute("CREATE TABLE instance(id INTEGER PRIMARY KEY CHECK(id=1),instance_id TEXT NOT NULL,settings BLOB NOT NULL,business TEXT NOT NULL DEFAULT '',version INTEGER NOT NULL DEFAULT 0 CHECK(version IN(0,1)),phase TEXT NOT NULL,operation_id TEXT NOT NULL DEFAULT '',code TEXT NOT NULL DEFAULT '')")
            db.execute('INSERT INTO instance SELECT * FROM instance_v2');db.execute('DROP TABLE instance_v2')
            db.execute('DROP TABLE operations');db.execute('CREATE TABLE operations(operation_id TEXT PRIMARY KEY,business TEXT NOT NULL,version INTEGER NOT NULL,time_utc TEXT NOT NULL)')
            identity=db.execute('SELECT instance_id,settings FROM instance').fetchone();operation=str(uuid.uuid4())
            db.execute("UPDATE instance SET business='forward',version=1,phase='starting',operation_id=?",(operation,))
            db.execute("INSERT INTO operations VALUES(?,'forward',1,'2026-11-25T00:00:00.000Z')",(operation,));db.execute('PRAGMA user_version=1')
        self.start();value=self.wait(lambda:self.business('1'));self.assertTrue(value['reselectable'])
        with sqlite3.connect(self.directory/'instance.sqlite') as db:
            self.assertEqual(db.execute('PRAGMA user_version').fetchone()[0],2)
            self.assertEqual(db.execute('SELECT instance_id,settings FROM instance').fetchone(),identity)
            self.assertEqual(db.execute('SELECT operation_id,business,version FROM operations').fetchone(),(operation,'forward',1))

    def test_missing_corrupt_or_inconsistent_state_never_reinitializes(self):
        duplicate = subprocess.run([*self.command,'--initialize-instance','--initialize-only'],env=self.env,stdout=self.log,stderr=self.log)
        self.assertNotEqual(duplicate.returncode,0)
        changed = [*self.command, '--origin','http://localhost:8000']
        self.assertNotEqual(subprocess.run(changed,env=self.env,stdout=self.log,stderr=self.log).returncode,0)
        (self.directory/'instance.sqlite').write_bytes(b'corrupt')
        self.assertNotEqual(subprocess.run(self.command,env=self.env,stdout=self.log,stderr=self.log).returncode,0)
        (self.directory/'instance.sqlite').unlink()
        self.assertNotEqual(subprocess.run(self.command,env=self.env,stdout=self.log,stderr=self.log).returncode,0)
        self.assertFalse((self.directory/'instance.sqlite').exists())


if __name__ == '__main__':
    unittest.main(argv=[__file__, *REMAINING])
