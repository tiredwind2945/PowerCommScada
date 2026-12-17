#!/usr/bin/env python3
"""IEC 104 first-value/retry acceptance for owned loopback simulators only."""
import argparse
import json
import os
from pathlib import Path
import socket
import socketserver
import struct
import subprocess
import tempfile
import threading
import time

from local_forward_capacity import fixture
from local_forward_http_integration import owns_listener, wait_for
from local_forward_performance import FORWARD, ORIGIN, PLATFORM, available_port, call, stop

API='/api/forward-local/v1/'


def le16(value):return struct.pack('<H',value)
def ioa(value):return value.to_bytes(3,'little')
def n16(value):return int.from_bytes(value,'little')


def asdu(kind,vsq,cause,ca,body):
    return bytes((kind,vsq,cause,0))+le16(ca)+body


class Link:
    def __init__(self,sock,deadline=None):
        self.sock=sock
        sock.setsockopt(socket.IPPROTO_TCP,socket.TCP_NODELAY,1)
        self.tx=self.rx=self.acked=0
        self.deadline=deadline

    def recv(self,n):
        result=bytearray()
        while len(result)<n:
            if self.deadline:
                remain=self.deadline-time.monotonic()
                if remain<=0:raise TimeoutError('IEC 104 operation deadline')
                self.sock.settimeout(remain)
            data=self.sock.recv(n-len(result))
            if not data:raise EOFError
            result+=data
        return bytes(result)

    def u(self,kind):self.sock.sendall(bytes((0x68,4,kind,0,0,0)))

    def send(self,payload):
        assert len(payload)<=249
        self.sock.sendall(bytes((0x68,len(payload)+4))+le16(self.tx<<1)+le16(self.rx<<1)+payload)
        self.tx=(self.tx+1)%32768

    def receive(self):
        start,size=self.recv(2)
        assert start==0x68 and 4<=size<=253
        raw=self.recv(size)
        if raw[0]&1==0:
            assert n16(raw[:2])>>1==self.rx,(n16(raw[:2])>>1,self.rx)
            self.acked=n16(raw[2:4])>>1
            self.rx=(self.rx+1)%32768
            self.sock.sendall(bytes((0x68,4,1,0))+le16(self.rx<<1))
            return raw[4:]
        if raw[0]==1:self.acked=n16(raw[2:4])>>1
        elif raw[0]==0x43:self.u(0x83)
        return raw[0]


def source_value(station,point,round_no,rows_per_channel):
    if (point+(station-1)*rows_per_channel)%3!=0:return (point+station+round_no)%2==0
    return float(station*20000+point+round_no*500000)


class Sources(socketserver.ThreadingTCPServer):
    allow_reuse_address=True
    request_queue_size=128
    daemon_threads=True

    def __init__(self,point_counts,rows_per_channel,fault_ca):
        super().__init__(('127.0.0.1',0),SimulatedSource)
        self.counts=point_counts
        self.rows_per_channel=rows_per_channel
        self.fault_ca=fault_ca
        self.phase=1
        self.fault_attempts=0
        self.guard=threading.Lock()
        self.sent={}
        self.connections=[]
        self.errors=[]
        self.thread=threading.Thread(target=self.serve_forever,daemon=True)
        self.thread.start()

    def restart(self,phase):
        with self.guard:
            self.phase=phase
            for sock in self.connections:
                try:sock.shutdown(socket.SHUT_RDWR)
                except OSError:pass

    def close(self):
        self.restart(0)
        self.shutdown();self.server_close();self.thread.join()


class SimulatedSource(socketserver.BaseRequestHandler):
    def handle(self):
        link=Link(self.request)
        server=self.server
        with server.guard:server.connections.append(self.request)
        try:
            self.request.settimeout(60)
            while True:
                payload=link.receive()
                if payload==0x07:link.u(0x0b);continue
                if payload==0x13:link.u(0x23);continue
                if not isinstance(payload,bytes) or payload[0]!=100:continue
                ca=n16(payload[4:6])
                assert n16(payload[2:4])&63==6 and ca in server.counts,(ca,payload.hex())
                with server.guard:
                    phase=server.phase
                    if phase==2 and ca==server.fault_ca:
                        server.fault_attempts+=1
                        if server.fault_attempts==1:return # peer drops before accepting GI
                link.send(asdu(100,1,7,ca,payload[6:]))
                pending={1:[],13:[]}
                for point in range(1,server.counts[ca]+1):
                    number=(ca-1)*server.rows_per_channel+point
                    value=source_value(ca,point,phase,server.rows_per_channel)
                    # IOAs and types are determined by the real configuration.
                    if number%3==0:pending[13].append(ioa(point)+struct.pack('<fB',value,0))
                    else:pending[1].append(ioa(point)+bytes((int(value),)))
                for kind,items in pending.items():
                    limit=60 if kind==1 else 30
                    for offset in range(0,len(items),limit):
                        while (link.tx-link.acked)%32768>=8:link.receive()
                        batch=items[offset:offset+limit]
                        link.send(asdu(kind,len(batch),20,ca,b''.join(batch)))
                link.send(asdu(100,1,10,ca,payload[6:]))
                with server.guard:server.sent[(phase,ca)]=time.monotonic()
        except (OSError,EOFError,TimeoutError):pass
        except Exception as error:
            with server.guard:server.errors.append(str(error))
        finally:
            with server.guard:server.connections.remove(self.request)


def configured(count,rows_per_channel,source_port,output_port):
    result=fixture(count,source_port,output_port)
    # The standard fixture keeps 10k points per channel. Repartition for this
    # acceptance run without altering destination IOAs or their IEC types.
    seed=result['channels'][0]
    result['channels']=[{**seed,'id':f'c-{i:03}','name':f'模拟来源 {i}','commonAddress':i,
                         'autoReconnect':True,'reconnectIntervalMs':1000}
        for i in range(1,(count+rows_per_channel-1)//rows_per_channel+1)]
    by_id={p['id']:p for p in result['points']}
    for mapping in result['mappings']:
        ordinal=mapping['address']
        binding=by_id[mapping['pointId']]
        binding['channelId']=result['channels'][(ordinal-1)//rows_per_channel]['id']
        binding['address']=binding['sourceOrder']=(ordinal-1)%rows_per_channel+1
    return result


def probe_session(port,count,rows_per_channel,phase,start,deadline,progress):
    with socket.create_connection(('127.0.0.1',port),timeout=2) as sock:
        link=Link(sock,deadline)
        link.u(0x07)
        while link.receive()!=0x0b:pass
        while time.monotonic()<deadline:
            link.send(asdu(100,1,6,1,b'\x00\x00\x00\x14'))
            seen=set()
            accepted=False
            while True:
                reply=link.receive()
                if not isinstance(reply,bytes):continue
                kind,vsq,cause=reply[:3]
                if kind==100 and cause==0x47:
                    assert not accepted and not seen
                    progress["negatives"]+=1;break
                if kind==100 and cause==7:
                    accepted=True;continue
                if kind==100 and cause==10:
                    assert accepted
                    if len(seen)==count:
                        return dict(phase=phase,points=count,**progress,seconds=round(time.monotonic()-start,3))
                    if progress["partialSnapshots"]<2:print(json.dumps(dict(phase=phase,initialPartialPoints=len(seen))),flush=True)
                    progress["partialSnapshots"]+=1;break
                if kind not in (1,13) or cause!=20:continue
                assert accepted, 'data before affirmative GI acknowledgement'
                stride=1 if kind==1 else 5
                position=6
                sequential=bool(vsq&128)
                address=0
                for index in range(vsq&127):
                    if not sequential or index==0:
                        address=int.from_bytes(reply[position:position+3],'little')
                        position+=3
                    else:address+=1
                    assert 1<=address<=count and address not in seen,('duplicate/range',address)
                    assert (13 if address%3==0 else 1)==kind,('type',address,kind)
                    station=(address-1)//rows_per_channel+1
                    point=(address-1)%rows_per_channel+1
                    expected=source_value(station,point,phase,rows_per_channel)
                    if kind==13:
                        value,quality=struct.unpack_from('<fB',reply,position)
                        assert value==expected and quality==0,('stale/value/quality',phase,address,value,expected,quality)
                    else:
                        value=reply[position]
                        assert value==int(expected),('stale/value/quality',phase,address,value,expected)
                    position+=stride
                    seen.add(address)
                assert position==len(reply)
            time.sleep(.5)
    raise TimeoutError(('GI readiness',phase,progress))

def probe(port,count,rows_per_channel,phase,start,deadline):
    progress=dict(negatives=0,partialSnapshots=0,receiverReconnects=0)
    # The bounded IEC 104 session explicitly disconnects if spontaneous
    # output outruns it. A reconnected master must request a new snapshot;
    # never splice together a partial response across sessions.
    while time.monotonic()<deadline:
        try:return probe_session(port,count,rows_per_channel,phase,start,deadline,progress)
        except (OSError,EOFError) as error:
            if time.monotonic()>=deadline:raise TimeoutError(('GI readiness',phase,progress)) from error
            progress["receiverReconnects"]+=1
            time.sleep(.75)
    raise TimeoutError(('GI readiness',phase,progress))


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--points',type=int,default=200000)
    parser.add_argument('--per-channel',type=int,default=5000)
    parser.add_argument('--deadline',type=int,default=250)
    parser.add_argument('--skip-initial-read',action='store_true')
    args=parser.parse_args()
    assert 2<=args.points<=200000 and 2<=args.per_channel<=10000 and 2<=(args.points+args.per_channel-1)//args.per_channel<=100
    count=args.points;rows=args.per_channel
    counts={i:min(rows,count-(i-1)*rows) for i in range(1,(count+rows-1)//rows+1)}
    source=Sources(counts,rows,max(counts))
    with tempfile.TemporaryDirectory(prefix='forward-first-values-') as name:
        base=Path(name)
        port,output=available_port(),available_port()
        while port==output:output=available_port()
        process=[]
        w={'Origin':ORIGIN,'Content-Type':'application/json'}
        with (base/'isolated.log').open('wb') as log:
            def start(*args):
                p=subprocess.Popen(args,stdout=log,stderr=log)
                process.append(p);return p
            try:
                platform=start(str(PLATFORM),'--forward-local','--data-dir',name,'--port',str(port),'--origin',ORIGIN)
                wait_for(lambda:owns_listener(platform.pid,port) or platform.poll() is not None)
                assert owns_listener(platform.pid,port)
                def start_forward():
                    sock=base/'runtime.sock'
                    p=start(str(FORWARD),'--local-runtime-socket',str(sock))
                    wait_for(lambda:sock.exists() or p.poll() is not None)
                    assert p.poll() is None
                    return p
                forward=start_forward()
                status,headers,data=call(port,'POST','/api/v1/auth/login',{'schemaVersion':'1','username':'admin','password':'admin123'},w)
                assert status==200
                w['Cookie']=next(v.split(';',1)[0] for k,v in headers if k.lower()=='set-cookie' and v.split(';',1)[0].split('=',1)[1])
                w['X-CSRF-Token']=json.loads(data)['csrfToken']
                config=configured(count,rows,source.server_address[1],output)
                begin=time.monotonic()
                status,_,data=call(port,'POST',API+'apply',{'schemaVersion':1,'expectedGeneration':'0','configuration':config},w)
                assert status==200,(status,data[:400]);result=json.loads(data)
                print(json.dumps(dict(step='published',points=count,channels=len(counts),
                    runtimeState=result.get('runtimeState'),seconds=round(time.monotonic()-begin,3))),flush=True)
                del config
                if not args.skip_initial_read:
                    print(json.dumps(probe(output,count,rows,1,begin,time.monotonic()+args.deadline)),flush=True)
                stop(forward)
                source.restart(2)
                begin=time.monotonic()
                forward=start_forward()
                deadline=begin+args.deadline
                def confirmed():
                    status,_,data=call(port,'GET',API+'status',headers={'Cookie':w['Cookie']})
                    if status!=200:return False
                    current=json.loads(data)
                    return current['generation']==result['generation'] and current['sha256']==result['sha256'] and current['runtimeState'] in ('running','degraded')
                wait_for(confirmed,timeout=args.deadline)
                report=probe(output,count,rows,2,begin,deadline)
                with source.guard:
                    assert not source.errors and source.fault_attempts>=2,(source.errors,source.fault_attempts)
                    assert all((2,ca) in source.sent for ca in counts),source.sent
                    report.update(retrySourceAttempts=source.fault_attempts,
                        lastSourceSentSeconds=round(max(source.sent[(2,ca)] for ca in counts)-begin,3))
                print(json.dumps(report),flush=True)
            except Exception:
                log.flush()
                print((base/'isolated.log').read_text(errors='replace')[-4500:],flush=True)
                if 'Cookie' in w:
                    for path in ('status','channels?channelId=c-001&channelId=c-002','diagnostics'):
                        try:
                            code,_,data=call(port,'GET',API+path,headers={'Cookie':w['Cookie']})
                            print('fixture diagnostics',path,code,data[:3000].decode(errors='replace'),flush=True)
                        except OSError:pass
                with source.guard:print(json.dumps(dict(sourceErrors=source.errors,sourceSent=len(source.sent),attempts=source.fault_attempts)),flush=True)
                raise
            finally:
                for p in reversed(process):stop(p)
                source.close()


if __name__=='__main__':main()
