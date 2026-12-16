#!/usr/bin/env python3
"""Full-size Forward-local control configuration over HTTP; loopback endpoints, no commands."""
import json
import sys
from pathlib import Path
import subprocess
import tempfile
import time

from local_forward_http_integration import ORIGIN, owns_listener, wait_for, stop
from local_forward_performance import available_port, call, PLATFORM

POINTS = 2048
ROUTES = 8192
BASE = '/api/forward-local/v1/'


def main():
    with tempfile.TemporaryDirectory(prefix='local-control-capacity-') as work:
        root = Path(work)
        port, output = available_port(), available_port()
        while output == port:
            output = available_port()
        input_port=available_port()
        while input_port in (port,output):
            input_port=available_port()
        sock = root/'runtime.sock'
        processes = []
        with (root/'process.log').open('ab') as log:
            def spawn(args):
                process = subprocess.Popen(args, stdin=subprocess.PIPE, stdout=log, stderr=log)
                processes.append(process)
                return process

            def server():
                process = spawn([str(PLATFORM), '--forward-local', '--data-dir', work, '--port', str(port), '--origin', ORIGIN])
                wait_for(lambda: owns_listener(process.pid,port) or process.poll() is not None)
                assert owns_listener(process.pid,port)
                return process

            def forward():
                process=spawn([str(PLATFORM),'--forward-local-control-runtime',str(sock)])
                wait_for(lambda: sock.exists() or process.poll() is not None)
                assert process.poll() is None
                return process

            def login():
                headers = {'Origin': ORIGIN, 'Content-Type': 'application/json'}
                status, response_headers, body = call(port, 'POST', '/api/v1/auth/login',
                    {'schemaVersion': '1', 'username': 'admin', 'password': 'admin123'}, headers)
                assert status == 200, (status, body[:500])
                headers['Cookie'] = next(v.split(';',1)[0] for k,v in response_headers if k.lower()=='set-cookie')
                headers['X-CSRF-Token'] = json.loads(body)['csrfToken']
                return headers

            try:
                fixture=spawn([sys.argv[1],str(input_port)])
                wait_for(lambda: owns_listener(fixture.pid,input_port) or fixture.poll() is not None)
                assert owns_listener(fixture.pid,input_port)
                platform = server()
                runtime = forward()
                headers = login()

                def request(method, path, body=None, expected=200):
                    status, _, raw = call(port,method,BASE+path,body,headers)
                    assert status == expected, (path,status,raw[:500])
                    return json.loads(raw)

                config=dict(schemaVersion=1,
                    channels=[dict(id='input',name='isolated input',enabled=True,protocol='iec104',
                        address='127.0.0.1',port=input_port,commonAddress=1,timeZone='UTC')],
                    points=[dict(id=f'p-{n:04}',name=f'isolated breaker {n}',channelId='input',type='single_point',
                        typeId=1,address=n,enabled=True) for n in range(1,POINTS+2)],
                    destinations=[dict(id='output',name='isolated output',enabled=True,protocol='iec104Server',
                        address='127.0.0.1',port=output,commonAddress=1,timeZone='UTC')],
                    mappings=[dict(id='observed',destinationId='output',pointId='p-0001',address=1,typeId=1,
                        operation='direct',scale=1,offset=0,enabled=True)])
                cfg=request('POST','apply',dict(schemaVersion=1,expectedGeneration='0',configuration=config))
                assert cfg['generation']=='1'
                wait_for(lambda: owns_listener(runtime.pid,output)
                    and request('GET','status')['runtimeState']=='running', timeout=25)
                target_url='control-targets'
                catalog=request('GET',target_url)

                def changes(operations,expect=200):
                    return request('POST',target_url+'/apply',dict(schemaVersion=1,
                        acquisitionSha256=catalog['acquisitionSha256'],expectedCatalogSha256=catalog['catalogSha256'],
                        operations=operations),expect)

                def operation(n,action):
                    return dict(action='save',target=dict(targetId='',channelId='input',pointId=f'p-{n:04}',
                        equipmentId=f'equipment-{n:04}',ioa=n,action=action))

                operations=[operation(n,action) for n in range(1,POINTS+1) for action in ('open','close')]
                started=time.monotonic()
                assert changes(operations[:257],400)
                for i in range(0,len(operations),256):
                    catalog=changes(operations[i:i+256])
                    assert len(catalog['targets'])==i+256
                assert changes([operation(POINTS+1,'open')],422)
                assert changes([dict(action="remove",targetId=catalog["targets"][1]["targetId"]),
                    operation(POINTS+1,"open")],422)
                after=request('GET',target_url)
                assert after['catalogSha256']==catalog['catalogSha256'] and len(after['targets'])==2*POINTS
                print(f'{POINTS} control points / {len(operations)} actions saved over HTTP in {time.monotonic()-started:.3f}s',flush=True)
                base='control-routes'
                state=request('GET',base)
                routes=[dict(ca=1,ioa=row['ioa']+alias*POINTS,peer='isolated-master',
                    point=f'up-{row["ioa"]+alias*POINTS}',target=row['targetId'],
                    action=row['action'],enabled=True,project='local-project',
                    revision=state['targetRevision'],sourceGeneration=cfg['generation'],unit='')
                    for row in after['targets'] for alias in range(2)]
                assert len(routes)==ROUTES

                def mutate(path,state,expected=200,**kwargs):
                    return request('POST',base+'/'+path,dict(schemaVersion=1,expectedGeneration=state['generation'],
                        draftSha256=state['draftSha256'],**kwargs),expected)

                started=time.monotonic()
                invalid={**routes[-1],'ioa':100000,'point':'extra'}
                assert mutate('draft',state,422,routes=[*routes,invalid])
                assert request('GET',base)['draft'] is None
                # Same row count, but one additional native TI45 address.
                overflow=mutate('draft',state,routes=[*routes[:-1],invalid])
                assert mutate('publish',overflow,422,activationPolicy='local104OnActivation')
                not_published=request('GET',base)
                assert not_published['generation']=='0' and not_published['published']==[]
                staged=mutate('draft',not_published,routes=routes)
                assert staged['draft']==routes and staged['published']==[]
                live=mutate('publish',staged,activationPolicy='local104OnActivation')
                assert live['runtimeApplyState']=='active', {k:v for k,v in live.items() if k not in ('published','draft','targets')}
                assert live['generation']=='1' and live['published']==routes
                archive=request('GET',base+'/backup')
                assert archive['routes']==routes
                print(f'{ROUTES} routes staged, activated on loopback, and exported in {time.monotonic()-started:.3f}s',flush=True)
                stop(platform)
                stop(runtime)
                if sock.exists():
                    assert sock.is_socket()
                    sock.unlink()
                platform=server()
                runtime=forward()
                headers=login()
                retained=request('GET',base)
                assert retained['generation']=='1' and retained['published']==routes
                assert request('GET',target_url)['catalogSha256']==catalog['catalogSha256']
                wait_for(lambda: owns_listener(runtime.pid,output)
                    and request('GET','status')['runtimeState']=='running', timeout=25)
                retry=request('POST',base+'/retry-apply',dict(schemaVersion=1,expectedGeneration='1'))
                assert retry['runtimeApplyState']=='active'
                imported=mutate('import',retained,package=archive)
                assert imported['draft']==routes and imported['published']==routes
                print('Restart, active generation and backup reimport verified; no command issued.',flush=True)
            except Exception:
                log.flush()
                print((root/'process.log').read_text(errors='replace')[-6000:],flush=True)
                raise
            finally:
                for process in reversed(processes):
                    stop(process)


if __name__=='__main__':
    main()
