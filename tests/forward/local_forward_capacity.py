#!/usr/bin/env python3
"""Reproducible standalone configuration budget test; no site, device or sustained load."""
import base64
import hashlib
import json
import os
from pathlib import Path
import socket
import sqlite3
import subprocess
import tempfile
import time
import uuid

from local_forward_http_integration import ORIGIN, owns_listener, wait_for, stop
from local_forward_performance import available_port, call, hwm, PLATFORM, FORWARD

BASE='/api/forward-local/v1/'


def compact(value):
    return json.dumps(value, ensure_ascii=False, separators=(',', ':'), sort_keys=True).encode()


def fixture(count, source_port, output_port):
    channels = [
        dict(id=f'acquisition-channel-{n:04}', name=f'合成站设备通道 {n}', protocol='iec104',
             enabled=True, address='127.0.0.1', port=source_port, commonAddress=n, timeZone='UTC')
        for n in range(1, (count+9999)//10000+1)]
    points, mappings = [], []
    for index in range(count):
        ordinal=index+1
        channel=channels[index//10000]['id']
        point_id=f'p-{hashlib.sha256(f"{channel}:{ordinal}".encode()).hexdigest()[:40]}'
        mapping_id=f'm-{hashlib.sha256(f"out:{point_id}".encode()).hexdigest()[:40]}'
        analog=ordinal%3==0
        points.append(dict(id=point_id, channelId=channel,
            name=f'合成变电站_间隔{index//120:04}_馈线设备通信数据_测点{ordinal:06}',
            type='analog' if analog else 'single_point', address=index%10000+1,
            typeId=13 if analog else 1, unit='kV' if analog else '',
            enabled=True, sourceOrder=index%10000+1, sourceSheet='合成站点表', sourceSheetOrder=1))
        mappings.append(dict(id=mapping_id, pointId=point_id, destinationId='forward-to-supervisor',
            enabled=True, address=ordinal, typeId=13 if analog else 1,
            operation='direct', scale=1, offset=0))
    return dict(schemaVersion=1, channels=channels, points=sorted(points,key=lambda p:p['id']),
        destinations=[dict(id='forward-to-supervisor',name='合成上级',protocol='iec104Server',
            enabled=True,address='127.0.0.1',port=output_port,commonAddress=1,timeZone='UTC')],
        mappings=sorted(mappings,key=lambda p:p['id']))


def main():
    count=int(os.environ.get('FORWARD_LOCAL_CAPACITY_POINTS','200000'))
    assert 1<=count<=200000
    with tempfile.TemporaryDirectory(prefix='forward-local-capacity-') as work, socket.socket() as source:
        source.bind(('127.0.0.1',0)); source.listen(256)
        port, output=available_port(), available_port()
        while output==port:output=available_port()
        data=Path(work)
        config=fixture(count,source.getsockname()[1],output)
        canonical=compact(config)
        fingerprint=hashlib.sha256(canonical).hexdigest()
        print(json.dumps(dict(points=count,mappings=count,configurationBytes=len(canonical),sha256=fingerprint)),flush=True)
        del canonical
        processes=[]
        with (data/'process.log').open('wb') as log:
            def spawn(args):
                p=subprocess.Popen(args,stdout=log,stderr=log)
                processes.append(p)
                return p
            try:
                platform=spawn([str(PLATFORM),'--forward-local','--data-dir',work,'--port',str(port),'--origin',ORIGIN])
                wait_for(lambda:owns_listener(platform.pid,port) or platform.poll() is not None)
                assert owns_listener(platform.pid,port)
                sock=data/'runtime.sock'
                forward=spawn([str(FORWARD),'--local-runtime-socket',str(sock)])
                wait_for(lambda:sock.exists() or forward.poll() is not None)
                assert forward.poll() is None
                status,response_headers,body=call(port,'POST','/api/v1/auth/login',
                    {'schemaVersion':'1','username':'admin','password':'admin123'},
                    {'Origin':ORIGIN,'Content-Type':'application/json'})
                assert status==200,(status,body[:400])
                cookie=next(v.split(';',1)[0] for key,v in response_headers if key.lower()=='set-cookie' and v.split(';',1)[0].split('=',1)[1])
                headers={'Cookie':cookie,'Origin':ORIGIN,'Content-Type':'application/json','X-CSRF-Token':json.loads(body)['csrfToken']}
                generation='0'
                def invoke(step,method,path,body=None,extra=None,acceptable=(200,)):
                    started=time.monotonic()
                    status,_,data_out=call(port,method,BASE+path,body,extra or headers)
                    print(json.dumps(dict(step=step,status=status,seconds=round(time.monotonic()-started,3),
                        responseBytes=len(data_out),platformHighWaterKiB=hwm(platform.pid),forwardHighWaterKiB=hwm(forward.pid))),flush=True)
                    assert status in acceptable,(step,status,data_out[:350])
                    return data_out
                if os.environ.get('FORWARD_LOCAL_IMPORT_EVIDENCE')=='1':
                    channel=config['channels'][0]
                    rows=sorted((p for p in config['points'] if p['channelId']==channel['id']),key=lambda p:p['address'])
                    raw=('pointId,name,typeId,ioa,unit\n'+''.join(
                        f'{p["id"]},{p["name"]},{p["typeId"]},{p["address"]},{p["unit"]}\n' for p in rows)).encode()
                    source_file=dict(fileId='sample-import-source',name='sample.csv',format='csv',
                        contentBase64=base64.b64encode(raw).decode(),sha256=hashlib.sha256(raw).hexdigest(),
                        sheetName='',headerRow=1,mapping={},defaults={})
                    checked=json.loads(invoke('source-baseline','POST','point-table/parse',dict(
                        schemaVersion=1,configuration=dict(schemaVersion=1,channels=[channel],points=[],destinations=[],mappings=[]),
                        channelId=channel['id'],file=source_file,reimport=True,resolutions={})))
                    imported=checked['configuration']
                    assert len(imported['points'])==len(rows)
                    print(json.dumps(dict(sourceBaselineRows=len(rows),originalCsvBytes=len(raw),
                        retainedBaselineBytes=len(compact(imported['channels'][0]['pointTable'])))),flush=True)
                draft=str(uuid.uuid4())
                saved=json.loads(invoke('save','POST','draft',dict(schemaVersion=1,draftId=draft,expectedGeneration=generation,configuration=config)))
                assert saved['draft']['sha256']==fingerprint
                receipt=json.loads(invoke('draft-metadata','GET','draft?draftId='+draft))
                assert 'configuration' not in receipt and receipt['draft']['sha256']==fingerprint
                published=json.loads(invoke('publish','POST','publish',dict(schemaVersion=1,draftId=draft)))
                generation=published['generation']
                assert generation=='1' and published['configurationSaved'] and published['sha256']==fingerprint
                # Poll until this generation is loaded, not until fake devices report 200k points.
                deadline=time.monotonic()+160
                while True:
                    status,_,state=call(port,'GET',BASE+'status',headers=headers)
                    state=json.loads(state)
                    if status==200 and state['runtimeState'] in ('running','degraded'):break
                    assert time.monotonic()<deadline,(status,state)
                    time.sleep(.15)
                raw=invoke('read','GET','configuration')
                readback=json.loads(raw)
                assert readback['configuration']==config and readback['sha256']==fingerprint
                del readback,raw
                archive=invoke('backup','GET','backup')
                zip_headers={**headers,'Content-Type':'application/zip'}
                preview=json.loads(invoke('preview','POST','backup/preview',archive,{**zip_headers,'X-Forward-Backup-Preview':'summary'}))
                assert preview['sha256']==fingerprint and 'configuration' not in preview
                assert preview['counts']==dict(channels=len(config['channels']),points=count,destinations=1,mappings=count)
                del preview
                cleared=json.loads(invoke('clear-fixture','POST','apply',dict(schemaVersion=1,expectedGeneration=generation,
                    configuration=dict(schemaVersion=1,channels=[],points=[],destinations=[],mappings=[]))))
                generation=cleared['generation']
                restored=json.loads(invoke('restore','POST','backup/restore',archive,{**zip_headers,'X-Expected-Generation':generation}))
                assert restored['generation']=='3' and restored['sha256']==fingerprint
                after_restore=invoke('restore-read','GET','configuration')
                assert json.loads(after_restore)['configuration']==config
                del after_restore
                db=sqlite3.connect(f'file:{data / "forward-config.sqlite"}?mode=ro',uri=True)
                assert db.execute('SELECT COUNT(*) FROM points').fetchone()[0]==count
                assert db.execute('SELECT COUNT(*) FROM mappings').fetchone()[0]==count
                assert db.execute('SELECT generation,sha256 FROM metadata').fetchone()==(3,fingerprint)
                db.close()
                print(json.dumps(dict(result='pass',archiveBytes=len(archive),sqliteBytes=(data/'forward-config.sqlite').stat().st_size)),flush=True)
            except Exception:
                log.flush()
                print((data/'process.log').read_text(errors='replace')[-5000:],flush=True)
                raise
            finally:
                for p in reversed(processes):stop(p)


if __name__=='__main__':main()
