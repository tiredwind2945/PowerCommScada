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

parser = argparse.ArgumentParser()
parser.add_argument('--binary',type=Path,required=True)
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

    def request(self,method,path,body=None):
        connection=http.client.HTTPConnection('127.0.0.1',self.port,timeout=5)
        connection.request(method,path,json.dumps(body) if body is not None else None,{'Origin':self.origin,'Content-Type':'application/json'})
        response=connection.getresponse();value=(response.status,response.read());connection.close();return value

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

    def test_previous_control_schema_is_rejected_without_migration(self):
        with sqlite3.connect(self.directory/'instance.sqlite') as db:db.execute('PRAGMA user_version=1')
        before=(self.directory/'instance.sqlite').read_bytes()
        result=subprocess.run(self.command,stdout=self.log,stderr=self.log,timeout=10)
        self.assertNotEqual(result.returncode,0)
        self.assertEqual((self.directory/'instance.sqlite').read_bytes(),before)


if __name__=='__main__':unittest.main(argv=[__file__,*remaining])
