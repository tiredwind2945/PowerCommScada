#!/usr/bin/env python3
"""Disposable native HTTP/SQLite checks of installation-time fixed business."""
import argparse
import http.client
import json
import os
from pathlib import Path
import signal
import socket
import sqlite3
import subprocess
import tempfile
import time
import unittest
import uuid

parser = argparse.ArgumentParser()
parser.add_argument('--binary',type=Path,required=True)
parser.add_argument('--rebuild-browser', action='store_true')
args, remaining = parser.parse_known_args()
BINARY=args.binary.resolve()


class InstanceEntryTests(unittest.TestCase):
    def setUp(self):
        self.temp=tempfile.TemporaryDirectory(prefix='pc-fixed-entry-')
        self.directory=Path(self.temp.name)/'data'
        self.directory.mkdir(mode=0o700)
        with socket.socket() as probe:
            probe.bind(('127.0.0.1',0));self.port=probe.getsockname()[1]
        self.origin=f'http://127.0.0.1:{self.port}'
        self.command=[str(BINARY),'--instance','--data-dir',str(self.directory),'--port',str(self.port),'--origin',self.origin,'--business','forward']
        self.log_path=Path(self.temp.name)/'runtime.log'
        self.log=self.log_path.open('wb')
        self.process=None
        subprocess.run([*self.command,'--initialize-instance','--initialize-only'],check=True,stdout=self.log,stderr=self.log,timeout=15)

    def tearDown(self):
        self.stop();self.log.close();self.temp.cleanup()

    def stop(self):
        if self.process and self.process.poll() is None:
            self.process.send_signal(signal.SIGTERM)
            self.process.wait(timeout=75)

    def row(self):
        with sqlite3.connect(self.directory/'instance.sqlite') as db:
            return db.execute('SELECT instance_id,business,version,phase FROM instance WHERE id=1').fetchone()

    def exchange(self,method,path,body=None,headers=None):
        connection=http.client.HTTPConnection('127.0.0.1',self.port,timeout=5)
        try:
            connection.request(method,path,json.dumps(body) if body is not None else None,
                               {'Origin':self.origin,'Content-Type':'application/json',**(headers or {})})
            response=connection.getresponse()
            return response.status,response.getheaders(),response.read()
        finally:
            connection.close()

    def request(self,method,path,body=None):
        status,_,payload=self.exchange(method,path,body)
        return status,payload

    def start(self):
        self.process=subprocess.Popen(self.command,stdout=self.log,stderr=self.log)
        deadline=time.monotonic()+30
        while time.monotonic()<deadline:
            try:
                status,body=self.request('GET','/api/v1/health')
                if status==200 and json.loads(body).get('business')=='forward' and self.row()[3]=='running':return
            except (OSError,http.client.HTTPException):pass
            if self.process.poll() is not None:self.fail(self.log_path.read_text()[-2000:])
            time.sleep(.1)
        self.fail(self.log_path.read_text()[-2000:])

    def test_business_is_fixed_before_any_http_or_authentication(self):
        self.assertEqual(self.row()[1:],('forward',1,'selected'))
        self.start()
        status,body=self.request('GET','/api/v1/web/business')
        self.assertEqual(status,200)
        value=json.loads(body)
        self.assertEqual(value['business'],'forward')
        self.assertFalse(value['writable'])
        self.assertFalse(value.get('reselectable',False))
        self.assertFalse((self.directory/'mysql').exists())
        self.assertFalse((self.directory/'mysql-control').exists())

    @unittest.skipUnless(os.name == 'posix', 'Requires a private Unix runtime socket')
    def test_explicit_isolated_control_runtime_stays_disarmed_without_enrollment(self):
        self.command.append('--isolated-forward-control')
        self.start()
        self.assertTrue((self.directory/'runtime.sock').is_socket())
        self.assertFalse((self.directory/'control-journal.sqlite').exists())
        self.assertFalse((self.directory/'control-node.sqlite').exists())
        self.assertEqual(self.request('GET','/api/v1/health')[0],200)

    def test_web_has_no_initialization_reselection_or_retry_mutation(self):
        self.start()
        for path in ('/api/v1/instance/business','/api/v1/instance/start','/api/v1/web/business','/api/v1/web/business/reselect'):
            self.assertIn(self.request('POST',path,{'business':'central'})[0],(404,405),path)
        self.assertEqual(self.row()[1:3],('forward',1))

    def test_restart_preserves_business_identity_and_original_install_receipt(self):
        before=self.row()[0:3]
        self.start();self.stop();self.start()
        self.assertEqual(self.row()[0:3],before)
        with sqlite3.connect(self.directory/'instance.sqlite') as db:
            self.assertEqual(db.execute('SELECT COUNT(*) FROM operations').fetchone(),(1,))

    def test_missing_business_and_changed_business_are_rejected(self):
        for command in (self.command[:-2],[*self.command[:-1],'central']):
            result=subprocess.run(command,stdout=self.log,stderr=self.log,timeout=10)
            self.assertNotEqual(result.returncode,0)
        self.assertEqual(self.row()[1:],('forward',1,'selected'))

    def test_existing_data_is_never_overwritten_by_native_initialize(self):
        before=(self.directory/'instance.sqlite').read_bytes()
        result=subprocess.run([*self.command,'--initialize-instance','--initialize-only'],stdout=self.log,stderr=self.log,timeout=10)
        self.assertNotEqual(result.returncode,0)
        self.assertEqual((self.directory/'instance.sqlite').read_bytes(),before)

    def test_rebuild_clears_forward_configuration_and_drafts(self):
        self.start()
        status,cookies,body=self.exchange('POST','/api/v1/auth/login',
            {'schemaVersion':'1','username':'admin','password':'admin123'})
        self.assertEqual(status,200)
        cookie=next(value.split(';',1)[0] for name,value in cookies if name.lower()=='set-cookie'
                    and value.startswith('PowerCommSCADA-Session=') and not value.startswith('PowerCommSCADA-Session=;'))
        headers={'Cookie':cookie,'X-CSRF-Token':json.loads(body)['csrfToken']}
        base='/api/forward-local/v1/'

        def api(method,endpoint,payload=None,expected=200,auth=headers):
            code,_,body=self.exchange(method,base+endpoint,payload,auth)
            self.assertEqual(code,expected,(endpoint,body))
            return json.loads(body)

        with socket.socket() as probe:
            probe.bind(('127.0.0.1',0))
            source_port=probe.getsockname()[1]
        initial=api('GET','configuration')
        configuration={
            'schemaVersion':1,'channels':[{'id':'old-source','name':'Test source','enabled':True,
                'protocol':'iec104','address':'127.0.0.1','port':source_port,'commonAddress':1,'timeZone':'UTC'}],
            'points':[{'id':'old-point','channelId':'old-source','name':'Test point','type':'analog',
                'address':2001,'typeId':13,'unit':'kV','enabled':True}],
            'destinations':[],'mappings':[],
        }
        active=api('POST','apply',{'schemaVersion':1,'expectedGeneration':initial['generation'],'configuration':configuration})
        draft_id=str(uuid.uuid4())
        api('POST','draft',{'schemaVersion':1,'draftId':draft_id,
                            'expectedGeneration':active['generation'],'configuration':configuration})
        operation_id=str(uuid.uuid4())
        operation={'schemaVersion':1,'operationId':operation_id,'expectedGeneration':active['generation'],
                   'confirmation':'重建工程'}
        api('POST','rebuild',operation,expected=401,auth={})
        api('POST','rebuild',{**operation,'confirmation':'清空'},expected=400)
        api('POST','rebuild',{**operation,'expectedGeneration':initial['generation']},expected=409)
        result=api('POST','rebuild',operation)
        generation=str(int(active['generation'])+1)
        self.assertEqual(result['generation'],generation)
        current=api('GET','configuration')
        self.assertEqual(current['instanceId'],initial['instanceId'])
        self.assertEqual(current['configuration'],{'schemaVersion':1,'channels':[],'points':[],'destinations':[],'mappings':[]})
        self.assertEqual(api('GET','draft?draftId='+draft_id,expected=409)['code'],'DRAFT_NOT_FOUND')
        drafts=api('GET','drafts')['drafts']
        self.assertEqual([(draft['draftId'],draft['state']) for draft in drafts],[(operation_id,'published')])
        self.assertEqual(api('GET','status')['generation'],generation)
        self.assertEqual(api('POST','rebuild',operation)['generation'],generation)
        if args.rebuild_browser:
            api('POST','apply',{'schemaVersion':1,'expectedGeneration':generation,'configuration':configuration})
            subprocess.run(['node',Path(__file__).resolve().parents[1]/'e2e/run_project_rebuild_browser.cjs',
                            self.origin,'forward'],check=True,timeout=140)

    def test_previous_control_schema_is_rejected_without_migration(self):
        with sqlite3.connect(self.directory/'instance.sqlite') as db:db.execute('PRAGMA user_version=1')
        before=(self.directory/'instance.sqlite').read_bytes()
        result=subprocess.run(self.command,stdout=self.log,stderr=self.log,timeout=10)
        self.assertNotEqual(result.returncode,0)
        self.assertEqual((self.directory/'instance.sqlite').read_bytes(),before)


if __name__=='__main__':unittest.main(argv=[__file__,*remaining])
