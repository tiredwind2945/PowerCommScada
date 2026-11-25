#!/usr/bin/env python3
"""Exercise SQLite selection -> real auxiliary/central startup on a disposable MySQL."""
import argparse
import http.client
import json
import os
from pathlib import Path
import re
import signal
import socket
import subprocess
import tempfile
import time
import uuid


def port():
    with socket.socket() as stream:
        stream.bind(('127.0.0.1',0));return stream.getsockname()[1]


def stop(process):
    if process and process.poll() is None:
        process.send_signal(signal.SIGTERM)
        try:process.wait(timeout=20)
        except subprocess.TimeoutExpired:process.kill();process.wait(timeout=5)


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--build-dir',type=Path,required=True)
    parser.add_argument('--evidence',type=Path,required=True)
    args=parser.parse_args();build=args.build_dir.resolve();evidence=args.evidence.resolve();evidence.mkdir(parents=True,exist_ok=True)
    root=Path(tempfile.mkdtemp(prefix='pc-instance-mysql-'));mysql=instance=None;report=[]
    try:
        database=root/'mysql';database.mkdir();db_port=port()
        with (evidence/'initialize.log').open('wb') as log:
            subprocess.run(['mysqld','--no-defaults','--initialize-insecure',f'--datadir={database}'],stdout=log,stderr=log,check=True,timeout=120)
        mysql=subprocess.Popen(['mysqld','--no-defaults',f'--datadir={database}',f'--port={db_port}','--bind-address=127.0.0.1',
            '--mysqlx=0','--innodb-buffer-pool-size=67108864',f'--socket={root}/mysql.sock',f'--pid-file={root}/mysql.pid',f'--log-error={evidence}/mysql.log'],stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL)
        client=['mysql','--no-defaults',f'--socket={root}/mysql.sock','-uroot','--batch','--skip-column-names']
        for _ in range(200):
            if mysql.poll() is not None:raise RuntimeError('disposable database failed')
            if subprocess.run(client,input='SELECT 1',text=True,stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL).returncode==0:break
            time.sleep(.1)
        else:raise RuntimeError('disposable database startup timed out')
        password=uuid.uuid4().hex
        subprocess.run(client,input=f"CREATE DATABASE powercommscada CHARACTER SET utf8mb4 COLLATE utf8mb4_0900_as_cs; CREATE USER 'powercommscada_app'@'127.0.0.1' IDENTIFIED BY '{password}'; GRANT ALL ON powercommscada.* TO 'powercommscada_app'@'127.0.0.1';",text=True,stdout=subprocess.DEVNULL,check=True)
        with (evidence/'migration.log').open('wb') as log:
            subprocess.run([build/'server/tools/migrate-mysql/powercommscada-migrate-mysql','--port',str(db_port),'--backup-confirmed'],env={**os.environ,'POWERCOMMSCADA_MYSQL_PASSWORD':password},stdout=log,stderr=log,check=True,timeout=120)
        schema=subprocess.check_output(client+['powercommscada'],input='SELECT MAX(logical_version) FROM powercommscada_schema_migrations;',text=True).strip()
        for business in ('auxiliary','central'):
            data=root/business;data.mkdir(mode=0o700);http_port=port();origin=f'http://127.0.0.1:{http_port}'
            config=root/f'{business}.json';credentials=root/f'{business}.env'
            command=[str(build/'server/app/powercommscada-server'),'--instance','--data-dir',str(data),'--origin',origin,'--port',str(http_port),
                '--scada-config',str(config),'--scada-secrets',str(credentials)]
            subprocess.run([*command,'--initialize-instance','--initialize-only'],check=True)
            log=(evidence/f'{business}.log').open('wb');instance=subprocess.Popen(command,stdout=log,stderr=log)
            def request(method,path,body=None,headers=None):
                connection=http.client.HTTPConnection('127.0.0.1',http_port,timeout=10)
                connection.request(method,path,None if body is None else json.dumps(body).encode(),headers or {})
                reply=connection.getresponse();result=reply.status,reply.read();connection.close();return result
            def wait(predicate):
                for _ in range(200):
                    if instance.poll() is not None:raise RuntimeError('instance exited; see evidence')
                    try:
                        result=predicate()
                        if result:return result
                    except (OSError,http.client.HTTPException):pass
                    time.sleep(.1)
                raise RuntimeError('instance startup timed out; see evidence')
            wait(lambda:request('GET','/api/v1/instance')[0]==200)
            assert not config.exists() and not credentials.exists()
            assert request('POST','/api/v1/auth/login',{})[0]==404
            # These inputs become necessary only after the user selects a platform business.
            config.write_text(json.dumps({'schemaVersion':1,'identity':{'enabled':True,'bootstrapDefaultAdministrator':True,
                'bootstrapInitialPasswordSecretRef':'env:POWERCOMM_INSTANCE_ADMIN',
                'mysql':{'host':'127.0.0.1','port':db_port,'databaseName':'powercommscada','username':'root','allowEmptyPassword':True},
                'passwordPepperSecretRefs':{'identity.password.pepper.v1':'env:POWERCOMM_INSTANCE_PEPPER'}},'forwardIngress':{'enabled':False}}))
            credentials.write_text("POWERCOMM_INSTANCE_ADMIN='Instance-Setup-Only!2026'\nPOWERCOMM_INSTANCE_PEPPER='"+'p'*32+"'\n");credentials.chmod(0o600)
            _,html=request('GET','/');token=re.search(rb'name="powercomm-instance-token" content="([0-9a-f]+)"',html).group(1).decode()
            status,raw=request('POST','/api/v1/instance/business',{'schemaVersion':'1','business':business,'expectedVersion':'0','operationId':str(uuid.uuid4())},
                {'Origin':origin,'Content-Type':'application/json','X-Instance-Token':token})
            assert status==200,(status,raw)
            wait(lambda:request('GET','/api/v1/web/business')[0]==200)
            status,raw=request('GET','/api/v1/health');health=json.loads(raw);assert status==200 and health['business']==business
            (evidence/f'{business}-health.json').write_text(json.dumps(health,indent=2))
            status,raw=request('POST','/api/v1/auth/login',{'schemaVersion':'1','username':'admin','password':'Instance-Setup-Only!2026'},
                {'Origin':origin,'Content-Type':'application/json'})
            assert status==200,(status,raw)
            report.append({'business':business,'selectedBeforePlatformInputs':True,'healthStatus':health['status'],'login':status,'schema':int(schema)})
            stop(instance);instance=None;log.close()
        (evidence/'result.json').write_text(json.dumps({'passed':True,'cases':report,'scope':'startup and authentication only'},indent=2))
        print(json.dumps(report))
    finally:
        stop(instance)
        if mysql and mysql.poll() is None:
            # mysqld may change its signal ownership; the dedicated temporary
            # socket is the authority for this isolated server's shutdown.
            subprocess.run(['mysql','--no-defaults',f'--socket={root}/mysql.sock','-uroot'],input='SHUTDOWN;',text=True,
                           stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL,timeout=15,check=True)
            mysql.wait(timeout=30)
        import shutil
        shutil.rmtree(root)


if __name__=='__main__':main()
