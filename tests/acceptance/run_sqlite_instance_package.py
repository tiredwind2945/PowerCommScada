#!/usr/bin/env python3
"""Fresh full-package v4 installation and local forwarding without platform inputs."""
import argparse
import http.client
import json
import os
from pathlib import Path
import re
import socket
import sqlite3
import sys
import tempfile
import time

ROOT=Path(__file__).resolve().parents[2]
sys.path.insert(0,str(ROOT/'packaging/product'))
import deploy
import runtime
from instance_host import plan_deployment
from instance_backup import BackupError


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--package',type=Path,required=True)
    parser.add_argument('--evidence',type=Path,required=True)
    args=parser.parse_args();evidence=args.evidence.resolve();evidence.mkdir(parents=True,exist_ok=True)
    with tempfile.TemporaryDirectory(prefix='pc-sqlite-install-') as temporary:
        root=Path(temporary);record=None
        plan=deploy.scenario_plan('unconfigured','combined',prefix=root/'prefix',config_dir=root/'config',data_dir=root/'data')
        try:
            record=deploy._stage_installation(args.package.resolve(),plan)
            assert record['schemaVersion']==4
            instance=Path(record['dataDir'])/'scada/instance.sqlite'
            with socket.socket() as probe:
                probe.bind(('127.0.0.1',0));port=probe.getsockname()[1]
            origin=f'http://127.0.0.1:{port}'
            with sqlite3.connect(instance) as db:
                settings=json.loads(db.execute('SELECT settings FROM instance').fetchone()[0]);settings.update(port=port,origin=origin)
                db.execute('UPDATE instance SET settings=?',(json.dumps(settings).encode(),))
            # The future platform configuration and secret file are absent.
            # Neither startup nor the selected forwarding branch may need them.
            Path(record['configRefs']['scada']).unlink();Path(record['configRefs']['scadaSecrets']).unlink()
            try:plan_deployment(record,control=lambda:True)
            except BackupError as error:
                assert str(error)=='SQLITE_INSTANCE_REQUIRES_ITS_OWN_BACKUP_AND_RECOVERY_WORKFLOW'
            else:raise AssertionError('legacy backup must reject the new instance before reading platform inputs')
            loaded,release,_=runtime.load_deployment(Path(record['prefix'])/'deployment.json')
            result=runtime.start(loaded,release,timeout=15)
            assert result['components']['Scada']['processReady']
            def request(method,path,body=None,headers=None):
                c=http.client.HTTPConnection('127.0.0.1',port,timeout=10);c.request(method,path,None if body is None else json.dumps(body).encode(),headers or {})
                response=c.getresponse();value=response.status,response.read();c.close();return value
            status,raw=request('GET','/api/v1/instance');assert status==200 and json.loads(raw)['business'] is None
            _,html=request('GET','/');token=re.search(rb'name="powercomm-instance-token" content="([0-9a-f]+)"',html).group(1).decode()
            status,raw=request('POST','/api/v1/instance/business',{'schemaVersion':'1','business':'forward','expectedVersion':'0','operationId':'package-first-selection'},
                {'Content-Type':'application/json','Origin':origin,'X-Instance-Token':token});assert status==200,(status,raw)
            for _ in range(200):
                try:
                    if request('GET','/api/v1/web/business')[0]==200:break
                except OSError:pass
                time.sleep(.05)
            else:raise RuntimeError('packaged forwarding startup timed out')
            status,raw=request('POST','/api/v1/auth/login',{'schemaVersion':'1','username':'admin','password':'admin123'},
                {'Content-Type':'application/json','Origin':origin});assert status==200,(status,raw)
            state=runtime.load_state(Path(record['dataDir'])/'.runtime');pid=state['processes']['Scada']['pid']
            children=Path(f'/proc/{pid}/task/{pid}/children').read_text().split()
            assert len(children)==2
            for process in [str(pid),*children]:assert not re.search('mysql|mariadb',Path(f'/proc/{process}/maps').read_text(),re.I)
            result={'passed':True,'deploymentVersion':4,'missingPlatformInputs':True,'selectedBusiness':'forward','login':status,'mysqlLibrariesLoaded':False}
            (evidence/'result.json').write_text(json.dumps(result,indent=2));print(json.dumps(result))
        finally:
            if record:
                try:runtime.stop(record)
                finally:
                    log=Path(record['dataDir'])/'.runtime/scada.log'
                    if log.exists():(evidence/'runtime.log').write_bytes(log.read_bytes())


if __name__=='__main__':main()
