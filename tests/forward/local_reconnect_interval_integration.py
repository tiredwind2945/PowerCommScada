#!/usr/bin/env python3
"""Measure the default IEC104 reconnect interval with an isolated local peer."""
import json
from pathlib import Path
import socket
import subprocess
import tempfile
import time

from local_forward_http_integration import FORWARD, ORIGIN, PLATFORM, owns_listener, request, stop, wait_for


def free_port():
    with socket.socket() as probe:
        probe.bind(('127.0.0.1', 0))
        return probe.getsockname()[1]


def main():
    platform = forward = None
    with tempfile.TemporaryDirectory(prefix='forward-reconnect-timing-') as data, socket.socket() as peer:
        peer.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        peer.bind(('127.0.0.1', 0)); peer.listen(); peer.settimeout(30)
        port=free_port()
        try:
            platform=subprocess.Popen([str(PLATFORM),'--forward-local','--data-dir',data,'--port',str(port),'--origin',ORIGIN],stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL)
            wait_for(lambda: owns_listener(platform.pid,port) or platform.poll() is not None)
            assert platform.poll() is None and owns_listener(platform.pid,port)
            headers={'Content-Type':'application/json','Origin':ORIGIN}
            status,response_headers,body=request(port,'POST','/api/v1/auth/login',json.dumps({'schemaVersion':'1','username':'admin','password':'admin123'}).encode(),headers)
            assert status==200
            cookie=next(v.split(';',1)[0] for k,v in response_headers if k.lower()=='set-cookie' and v.split(';',1)[0].split('=',1)[1])
            headers.update({'Cookie':cookie,'X-CSRF-Token':json.loads(body)['csrfToken']})
            sock=Path(data)/'runtime.sock'
            forward=subprocess.Popen([str(FORWARD),'--local-runtime-socket',str(sock)],stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL)
            wait_for(lambda: sock.exists() or forward.poll() is not None)
            assert forward.poll() is None
            config={'schemaVersion':1,'channels':[{'id':'c','name':'device','enabled':True,'protocol':'iec104',
                'address':'127.0.0.1','port':peer.getsockname()[1],'commonAddress':1,'timeZone':'UTC',
                'automaticGeneralInterrogation':False}],'points':[],'destinations':[],'mappings':[]}
            body=json.dumps({'schemaVersion':1,'expectedGeneration':'0','configuration':config}).encode()
            status,_,result=request(port,'POST','/api/forward-local/v1/apply',body,headers)
            assert status==200,(status,result)
            first,_=peer.accept(); first.settimeout(5); first.recv(1024)
            first.shutdown(socket.SHUT_RDWR); first.close(); closed=time.monotonic()
            second,_=peer.accept(); delay=time.monotonic()-closed
            second.close()
            # Qt's default coarse timer may fire up to 5% early.
            assert 18.5<=delay<=27, f'default reconnect took {delay:.2f}s'
            print(f'default disconnected channel reconnected after {delay:.2f}s',flush=True)
        finally:
            stop(forward);stop(platform)


if __name__=='__main__':
    main()
