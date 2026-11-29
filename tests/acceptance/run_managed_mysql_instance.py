#!/usr/bin/env python3
"""New packaged instance: platform selection prepares its own MySQL, no admin input."""
import argparse
import hashlib
import http.client
import json
import os
from pathlib import Path
import re
import socket
import sqlite3
import subprocess
import sys
import tempfile
import time
import uuid
sys.path.insert(0,str(Path(__file__).resolve().parents[2]/'packaging/product'))
import deploy
import runtime


def main():
    parser=argparse.ArgumentParser(description=__doc__);parser.add_argument('--package',type=Path,required=True);parser.add_argument('--evidence',type=Path,required=True);parser.add_argument('--browser-fixture',type=Path)
    args=parser.parse_args();evidence=args.evidence.resolve();evidence.mkdir(parents=True,exist_ok=True)
    with tempfile.TemporaryDirectory(prefix='pc-managed-instance-') as temporary:
        root=Path(temporary);record=None;report=[]
        try:
            record=deploy._stage_installation(args.package.resolve(),deploy.scenario_plan('unconfigured','combined',prefix=root/'prefix',config_dir=root/'config',data_dir=root/'data'))
            directory=Path(record['dataDir'])/'scada';instance=directory/'instance.sqlite'
            with socket.socket() as probe:probe.bind(('127.0.0.1',0));port=probe.getsockname()[1]
            origin=f'http://127.0.0.1:{port}'
            with sqlite3.connect(instance) as db:
                settings=json.loads(db.execute('SELECT settings FROM instance').fetchone()[0]);settings.update(port=port,origin=origin);db.execute('UPDATE instance SET settings=?',(json.dumps(settings).encode(),))
            loaded,release,_=runtime.load_deployment(root/'prefix/deployment.json')
            runtime.start(loaded,release,timeout=15)
            def request(method,path,body=None,headers=None):
                c=http.client.HTTPConnection('127.0.0.1',port,timeout=15);c.request(method,path,json.dumps(body) if body is not None else None,headers or {});r=c.getresponse();value=r.status,r.getheaders(),r.read();c.close();return value
            def wait(predicate,seconds=220):
                deadline=time.monotonic()+seconds
                while time.monotonic()<deadline:
                    try:
                        value=predicate()
                        if value:return value
                    except (OSError,http.client.HTTPException):pass
                    time.sleep(.1)
                raise RuntimeError('managed platform did not reach expected state; inspect preserved logs')
            def business(version=None):
                status,_,raw=request('GET','/api/v1/web/business')
                if status!=200:return None
                value=json.loads(raw)
                if version and value.get('operationStatus')=='failed':raise RuntimeError('platform preparation failed: '+value.get('operationCode','unknown'))
                return value if value.get('runtimeReady') and (version is None or value['version']==str(version)) else None
            def login():
                status,headers,raw=request('POST','/api/v1/auth/login',{'schemaVersion':'1','username':'admin','password':'admin123'},{'Origin':origin,'Content-Type':'application/json'});assert status==200,(status,raw)
                cookie=next(v.split(';',1)[0] for n,v in headers if n.lower()=='set-cookie' and v.split(';',1)[0].split('=',1)[1])
                return {'Origin':origin,'Content-Type':'application/json','Cookie':cookie,'X-CSRF-Token':json.loads(raw)['csrfToken']}
            def select_target(target,version):
                operation=str(uuid.uuid4());status,_,raw=request('POST','/api/v1/web/business/reselect',{'schemaVersion':'1','business':target,'expectedVersion':str(version),'operationId':operation},login());assert status==200,(status,raw)
                value=wait(lambda:business(version+1));assert value['business']==target,value
                assert request('GET','/api/v1/web/context',headers=login())[0]==200
                report.append({'business':target,'version':version+1,'login':True,'context':True})
                return value
            assert not (directory/'mysql').exists() and not (directory/'mysql-control').exists()
            _,_,html=request('GET','/');token=re.search(rb'name="powercomm-instance-token" content="([0-9a-f]+)"',html).group(1).decode()
            status,_,raw=request('POST','/api/v1/instance/business',{'schemaVersion':'1','business':'forward','expectedVersion':'0','operationId':str(uuid.uuid4())},{'Origin':origin,'Content-Type':'application/json','X-Instance-Token':token});assert status==200,(status,raw)
            wait(lambda:business(1));assert not (directory/'mysql').exists() and not (directory/'mysql-control').exists()
            assert Path(record['configRefs']['scadaSecrets']).read_text().startswith('# Provision')
            if args.browser_fixture:
                args.browser_fixture.write_text(json.dumps({'origin':origin,'directory':str(directory),'record':str(root/'prefix/deployment.json')}))
                try:
                    while args.browser_fixture.exists():time.sleep(.2)
                finally:args.browser_fixture.unlink(missing_ok=True)
                return
            select_target('auxiliary',1)
            marker=json.loads((directory/'mysql-control/ready.json').read_text());secret_hash=hashlib.sha256(Path(record['configRefs']['scadaSecrets']).read_bytes()).hexdigest()
            assert marker['schema']==65 and marker['secretsSha256']==secret_hash
            journal=(directory/'mysql-control/bootstrap.jsonl').read_bytes();select_target('central',2)
            select_target('forward',3)
            state=runtime.load_state(Path(record['dataDir'])/'.runtime');pid=state['processes']['Scada']['pid']
            children=Path(f'/proc/{pid}/task/{pid}/children').read_text().split();assert len(children)==2,children
            for child in [str(pid),*children]:assert not re.search('mysql|mariadb',Path(f'/proc/{child}/maps').read_text(),re.I)
            assert not (directory/'mysql/mysql.pid').exists(),'forward must stop its managed database'
            select_target('auxiliary',4)
            assert json.loads((directory/'mysql-control/ready.json').read_text())==marker
            assert (directory/'mysql-control/bootstrap.jsonl').read_bytes()==journal
            assert hashlib.sha256(Path(record['configRefs']['scadaSecrets']).read_bytes()).hexdigest()==secret_hash
            runtime.stop(record);runtime.start(loaded,release,timeout=15);assert wait(lambda:business(5))['business']=='auxiliary';login()
            admin=directory/'mysql-control/admin.cnf'
            sql="INSERT INTO project_revisions(revision_id,project_id,based_on_revision_id,revision_number,revision_status,change_note,row_version,created_at,updated_at) VALUES('managed-empty-draft','default-project',NULL,1,'draft','Reselection guard test',1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6));"
            subprocess.run(['mysql','--defaults-file='+str(admin),'--protocol=SOCKET','--socket='+str(directory/'mysql/mysql.sock'),'--database=powercommscada'],input=sql,text=True,check=True,stdout=subprocess.DEVNULL,stderr=subprocess.PIPE)
            assert not business(5)['reselectable']
            status,_,raw=request('POST','/api/v1/web/business/reselect',{'schemaVersion':'1','business':'forward','expectedVersion':'5','operationId':str(uuid.uuid4())},login());assert status==409 and json.loads(raw)['code']=='WEB_BUSINESS_CONFIGURED',(status,raw)
            result={'passed':True,'noDatabaseBeforePlatformSelection':True,'administratorCredentialsRequested':False,'platforms':report,'schema':marker['schema'],'managedDatabaseStoppedForForward':True,'databaseIdentityAndSecretsRetained':True,'restartLogin':True,'configuredDenied':True}
            (evidence/'result.json').write_text(json.dumps(result,indent=2));print(json.dumps(result))
        finally:
            if record:
                runtime.stop(record)
                for name,path in [('runtime.log',Path(record['dataDir'])/'.runtime/scada.log'),('bootstrap.jsonl',directory/'mysql-control/bootstrap.jsonl'),('schema.jsonl',directory/'mysql-control/schema.jsonl'),('initialization.log',directory/'mysql-control/initialization.log'),('mysql.log',directory/'mysql/mysql.log')]:
                    if path.exists():(evidence/name).write_bytes(path.read_bytes())
if __name__=='__main__':main()
