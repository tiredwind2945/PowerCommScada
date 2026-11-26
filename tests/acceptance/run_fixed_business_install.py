#!/usr/bin/env python3
"""Real disposable package: fixed login, restart, destructive reinstallation."""
import argparse
import hashlib
import http.client
import json
from pathlib import Path
import socket
import sqlite3
import sys
import tempfile

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'packaging/product'))
import installer
import runtime


def main():
    parser=argparse.ArgumentParser()
    parser.add_argument('--package',type=Path,required=True)
    parser.add_argument('--evidence',type=Path,required=True)
    args=parser.parse_args()
    args.evidence.mkdir(parents=True,exist_ok=True)
    temporary=tempfile.TemporaryDirectory(prefix='pc-fixed-real-')
    root=Path(temporary.name)/'instance'
    with socket.socket() as probe:
        probe.bind(('127.0.0.1',0));port=probe.getsockname()[1]
    origin=f'http://127.0.0.1:{port}'
    def request(method,path,body=None,cookie=None):
        connection=http.client.HTTPConnection('127.0.0.1',port,timeout=10)
        headers={'Origin':origin,'Content-Type':'application/json'}
        if cookie:headers['Cookie']=cookie
        connection.request(method,path,json.dumps(body) if body is not None else None,headers)
        reply=connection.getresponse();value=(reply.status,reply.getheaders(),reply.read());connection.close();return value
    results=[];identities=set();mysql_ids=set();pepper_hashes=set()
    try:
        # Reinstall the same business too: it must never reuse an existing DB.
        for business in ('forward','auxiliary','central','central','forward'):
            previous = root/'old-project-do-not-preserve'
            result=installer.install(args.package,root,business,port,'process')
            assert not previous.exists()
            assert result['phase']=='ready' and result['instanceId'] not in identities
            identities.add(result['instanceId'])
            record,release,_=runtime.load_deployment(root/'install/deployment.json')
            assert record['scenario']==business and record['schemaVersion']==5
            status,_,body=request('GET','/api/v1/web/business');setting=json.loads(body)
            assert status==200 and setting['state']=='fixed' and setting['business']==business
            assert setting['writable'] is False and not setting.get('reselectable',False)
            for path in ('/api/v1/instance/business','/api/v1/instance/start','/api/v1/web/business','/api/v1/web/business/reselect'):
                assert request('POST',path,{'business':'forward'})[0] in (404,405),path
            assert request('POST','/api/v1/auth/login',{'schemaVersion':'1','username':'admin','password':'wrong-password'})[0]==401
            status,headers,body=request('POST','/api/v1/auth/login',{'schemaVersion':'1','username':'admin','password':'admin123'})
            assert status==200,(business,status)
            session=json.loads(body)
            cookie=next(value.split(';',1)[0] for name,value in headers if name.lower()=='set-cookie' and value.split(';',1)[0].split('=',1)[1])
            assert request('GET','/api/v1/auth/me',cookie=cookie)[0]==200
            if business=='forward':
                assert not (root/'data/scada/mysql').exists()
                assert not (root/'data/scada/mysql-control').exists()
                database_id=None
            else:
                marker=json.loads((root/'data/scada/mysql-control/ready.json').read_text())
                database_id=marker['serverUuid']
                assert database_id not in mysql_ids
                mysql_ids.add(database_id)
                credential_hash=hashlib.sha256((root/'config/scada/secrets.env').read_bytes()).hexdigest()
                assert credential_hash not in pepper_hashes
                pepper_hashes.add(credential_hash)
            # Restart the same instance without selecting business or recreating storage.
            runtime.stop(record)
            assert not installer.owned_processes(root)
            runtime.start(record,release,timeout=60)
            assert installer.read_identity(record)==(result['instanceId'],'1')
            if database_id:
                assert json.loads((root/'data/scada/mysql-control/ready.json').read_text())['serverUuid']==database_id
            previous.write_text('this entire instance is disposable')
            results.append({'business':business,'instanceId':result['instanceId'],'mysqlUuid':database_id,
                            'login':True,'restart':True,'oldDataDeleted':True,'selectionWritesRejected':True})
        (args.evidence/'real-package.json').write_text(json.dumps({'passed':True,'results':results},ensure_ascii=False,indent=2))
        print(json.dumps({'passed':True,'installations':len(results),'distinctInstances':len(identities),'distinctMysqlServers':len(mysql_ids)}))
    finally:
        installer.erase_instance(root)
        temporary.cleanup()


if __name__=='__main__':main()
