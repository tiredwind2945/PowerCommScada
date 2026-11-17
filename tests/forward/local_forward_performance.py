#!/usr/bin/env python3
"""Isolated 10k/50k input + IEC104 mapping timing; not a throughput benchmark."""
import base64
import http.client
import json
import os
from pathlib import Path
import signal
import socket
import subprocess
import tempfile
import time

ROOT=Path(__file__).resolve().parents[2]
PLATFORM=Path(os.environ.get('FORWARD_LOCAL_PLATFORM',ROOT/'.build/linux/server/app/powercommscada-server'))
FORWARD=Path(os.environ.get('FORWARD_LOCAL_FORWARD',ROOT/'.build/linux/server/forward/powercomm-forwarderd'))
ORIGIN='https://local.example'


def call(port,method,path,body=None,headers=None):
    connection=http.client.HTTPConnection('127.0.0.1',port,timeout=240)
    if isinstance(body,dict): body=json.dumps(body,ensure_ascii=False,separators=(',',':')).encode()
    connection.request(method,path,body=body,headers=headers or {})
    response=connection.getresponse(); result=(response.status,response.getheaders(),response.read()); connection.close(); return result


def available_port():
    probe=socket.socket(); probe.bind(('127.0.0.1',0)); port=probe.getsockname()[1]; probe.close(); return port


def stop(process):
    if process and process.poll() is None:
        process.send_signal(signal.SIGTERM)
        try: process.wait(timeout=20)
        except subprocess.TimeoutExpired: process.kill(); process.wait(timeout=5)


def hwm(pid):
    for line in Path(f'/proc/{pid}/status').read_text().splitlines():
        if line.startswith('VmHWM:'): return int(line.split()[1])
    return None


def canonical(configuration):
    return {key: sorted(value,key=lambda row: row['id']) if isinstance(value,list) else value
            for key,value in configuration.items()}


def main():
    # All source connections target this owned listener, which stays open.
    source=socket.socket(); source.bind(('127.0.0.1',0)); source.listen(5)
    port=available_port(); target=available_port()
    while target==port: target=available_port()
    platform=forward=None
    with tempfile.TemporaryDirectory(prefix='forward-local-perf-') as data:
        try:
            platform=subprocess.Popen([str(PLATFORM),'--forward-local','--data-dir',data,'--port',str(port),'--origin',ORIGIN],stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL)
            from local_forward_http_integration import owns_listener,wait_for
            wait_for(lambda:owns_listener(platform.pid,port) or platform.poll() is not None)
            assert platform.poll() is None and owns_listener(platform.pid,port)
            forward=subprocess.Popen([str(FORWARD),'--local-runtime-socket',str(Path(data)/'runtime.sock')],stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL)
            wait_for(lambda:(Path(data)/'runtime.sock').exists() or forward.poll() is not None)
            assert forward.poll() is None
            status,headers,body=call(port,'POST','/api/v1/auth/login',{'schemaVersion':'1','username':'admin','password':'admin123'},
                                     {'Origin':ORIGIN,'Content-Type':'application/json'})
            assert status==200,(status,body)
            cookie=next(value.split(';',1)[0] for name,value in headers if name.lower()=='set-cookie' and value.split(';',1)[0].split('=',1)[1])
            csrf=json.loads(body)['csrfToken']; headers={'Cookie':cookie,'Origin':ORIGIN,'X-CSRF-Token':csrf,'Content-Type':'application/json'}
            auth={'Cookie':cookie}; base='/api/forward-local/v1/'
            config={'schemaVersion':1,'channels':[{'id':'c1','name':'source','enabled':True,'protocol':'iec104',
                'address':'127.0.0.1','port':source.getsockname()[1],'commonAddress':1,'timeZone':'UTC'}],
                'points':[],'destinations':[{'id':'d1','name':'target','enabled':True,'protocol':'iec104Server',
                'address':'127.0.0.1','port':target,'commonAddress':1,'timeZone':'UTC'}],'mappings':[]}
            generation='0'; report=[]; total_parse=0.0
            for chunk in range(5):
                first=chunk*10000+1
                csv=('address,name\n'+''.join(f'{n},point-{n}\n' for n in range(first,first+10000))).encode()
                request={'schemaVersion':1,'configuration':config,'channelId':'c1','format':'csv',
                         'contentBase64':base64.b64encode(csv).decode(),'columns':{'address':0,'name':1},
                         'headerRow':1,'generateIds':True,'defaultTypeId':1}
                started=time.monotonic(); status,_,body=call(port,'POST',base+'point-table/parse',request,headers)
                assert status==200,(status,body[:1000]); total_parse+=time.monotonic()-started
                config=json.loads(body)['configuration']
                if chunk not in (0,4): continue
                config['mappings']=[{'id':f'm{p["address"]:05d}','pointId':p['id'],'destinationId':'d1',
                                     'enabled':True,'address':p['address'],'typeId':1} for p in config['points']]
                started=time.monotonic(); status,_,body=call(port,'POST',base+'apply',
                    {'schemaVersion':1,'expectedGeneration':generation,'configuration':config},headers)
                elapsed=time.monotonic()-started; assert status==200,(status,body[:1000]); generation=json.loads(body)['generation']
                started=time.monotonic(); deadline=started+120
                while True:
                    code,_,value=call(port,'GET',base+'status',headers=auth); payload=json.loads(value)
                    if code==200 and payload.get('runtimeState') in ('running','degraded'): break
                    if time.monotonic()>deadline: raise AssertionError((code,payload))
                    time.sleep(.1)
                startup=time.monotonic()-started
                started=time.monotonic(); code,_,archive=call(port,'GET',base+'backup',headers=auth)
                assert code==200,code
                zip_headers={'Cookie':cookie,'Origin':ORIGIN,'X-CSRF-Token':csrf,'Content-Type':'application/zip'}
                code,_,preview=call(port,'POST',base+'backup/preview',archive,zip_headers)
                assert code==200,code
                decoded=json.loads(preview)['configuration']; assert canonical(decoded)==canonical(config)
                backup=time.monotonic()-started
                config['channels'][0]['name']='changed-before-restore'
                code,_,changed=call(port,'POST',base+'apply',
                    {'schemaVersion':1,'expectedGeneration':generation,'configuration':config},headers)
                assert code==200,(code,changed[:1000]); generation=json.loads(changed)['generation']
                config['channels'][0]['name']='source'
                zip_headers['X-Expected-Generation']=generation
                started=time.monotonic(); code,_,restored=call(port,'POST',base+'backup/restore',archive,zip_headers)
                assert code==200,(code,restored[:1000]); generation=json.loads(restored)['generation']
                code,_,restored_config=call(port,'GET',base+'configuration',headers=auth)
                assert code==200 and canonical(json.loads(restored_config)['configuration'])==canonical(config)
                restore=time.monotonic()-started
                report.append({'points':len(config['points']),'mappings':len(config['mappings']),
                    'parseAccumulatedSeconds':round(total_parse,3),'saveApplySeconds':round(elapsed,3),
                    'runningAfterResponseSeconds':round(startup,3),'backupAndPreviewSeconds':round(backup,3),
                    'restoreAndReadSeconds':round(restore,3),
                    'archiveBytes':len(archive),'platformHighWaterKiB':hwm(platform.pid),'forwardHighWaterKiB':hwm(forward.pid)})
                print(json.dumps(report[-1],ensure_ascii=False),flush=True)
                # A further import edits only the in-memory configuration candidate.
            print(json.dumps(report,ensure_ascii=False))
        finally:
            stop(forward); stop(platform); source.close()


if __name__=='__main__': main()
