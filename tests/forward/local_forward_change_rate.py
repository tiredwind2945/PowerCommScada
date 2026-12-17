#!/usr/bin/env python3
"""IEC 104 telemetry-throughput benchmark on owned loopback sockets only."""
import argparse
from collections import defaultdict
import json
import http.client
import queue
import select
import socket
import socketserver
import struct
import subprocess
import tempfile
import threading
import time
from pathlib import Path

from local_forward_first_values import API, Link, asdu, configured, ioa, n16, probe, source_value
from local_forward_http_integration import owns_listener, wait_for
from local_forward_performance import FORWARD, ORIGIN, PLATFORM, available_port, call, stop


class Fleet(socketserver.ThreadingTCPServer):
    daemon_threads = True
    allow_reuse_address = True
    request_queue_size = 128

    def __init__(self, count, rows):
        super().__init__(('127.0.0.1', 0), Station)
        self.count, self.rows = count, rows
        self.sockets, self.stations, self.errors = set(), {}, []
        self.lock = threading.Lock()
        self.device_values = {}
        self.server_thread = threading.Thread(target=self.serve_forever, daemon=True)
        self.server_thread.start()

    def close(self):
        with self.lock:
            for conn in self.sockets:
                try:
                    conn.shutdown(socket.SHUT_RDWR)
                except OSError:
                    pass
        self.shutdown()
        self.server_close()
        self.server_thread.join()


class Station(socketserver.BaseRequestHandler):
    def handle(self):
        s = self.server
        conn = self.request
        conn.settimeout(12)
        link = Link(conn)
        self.jobs = queue.Queue(maxsize=128)
        self.ca = None
        with s.lock:
            s.sockets.add(conn)
        try:
            while True:
                if self.ca is not None:
                    try:
                        job = self.jobs.get_nowait()
                    except queue.Empty:
                        pass
                    else:
                        self.deliver(link, job)
                        continue
                if not select.select([conn], [], [], .004 if self.ca is not None else .25)[0]:
                    continue
                msg = link.receive()
                if msg == 0x07:
                    link.u(0x0b)
                elif msg == 0x13:
                    link.u(0x23)
                elif isinstance(msg, bytes) and msg[0] == 100:
                    ca = n16(msg[4:6])
                    assert 1 <= ca <= (s.count + s.rows - 1) // s.rows and (msg[2] & 63) == 6
                    self.snapshot(link, ca, msg[6:])
                    self.ca = ca
                    with s.lock:
                        s.stations[ca] = self
        except (OSError, EOFError) as error:
            with s.lock:
                s.errors.append((self.ca, type(error).__name__, str(error)))
        except Exception as error:
            with s.lock:
                s.errors.append((self.ca, type(error).__name__, repr(error)))
        finally:
            with s.lock:
                s.sockets.discard(conn)
                if s.stations.get(self.ca) is self:
                    s.stations.pop(self.ca)

    @staticmethod
    def window(link):
        while (link.tx - link.acked) % 32768 >= 8:
            link.receive()

    def snapshot(self, link, ca, body):
        s = self.server
        link.send(asdu(100, 1, 7, ca, body))
        for kind, limit in ((1, 60), (13, 30)):
            items = []
            for local in range(1, min(s.rows, s.count - (ca-1)*s.rows) + 1):
                ordinal = (ca-1)*s.rows + local
                if (ordinal % 3 == 0) != (kind == 13):
                    continue
                value = s.device_values.get(ordinal,source_value(ca,local,1,s.rows))
                items.append(ioa(local) + (struct.pack('<fB', value, 0) if kind == 13 else bytes([value])))
            for i in range(0, len(items), limit):
                self.window(link)
                batch = items[i:i+limit]
                link.send(asdu(kind, len(batch), 20, ca, b''.join(batch)))
        self.window(link)
        link.send(asdu(100, 1, 10, ca, body))

    def deliver(self, link, job):
        # Only this thread writes/reads the connection, including APCI sequence state.
        deadline, rows, latched = job
        for kind, limit in ((1, 60), (13, 30)):
            items = [r for r in rows if r[0] == kind]
            for i in range(0, len(items), limit):
                self.window(link)
                batch = items[i:i+limit]
                now = time.monotonic()
                objects = bytearray()
                for _, local, record in batch:
                    record[1] = now
                    objects.extend(ioa(local))
                    objects.extend(struct.pack('<fB', record[0], 0) if kind == 13 else bytes([record[0]]))
                link.send(asdu(kind, len(batch), 3, self.ca, objects))
        latched.put((deadline, time.monotonic(), len(rows)))


def objects(data):
    kind, vsq, cause = data[:3]
    if kind not in (1, 13) or cause not in (3, 20):
        return
    pos, addr = 6, 0
    for index in range(vsq & 127):
        if index == 0 or not vsq & 128:
            addr = int.from_bytes(data[pos:pos+3], 'little')
            pos += 3
        else:
            addr += 1
        if kind == 13:
            value, quality = struct.unpack_from('<fB', data, pos)
            pos += 5
        else:
            value, quality = data[pos] & 1, data[pos] & 0xfe
            pos += 1
        yield addr, value, quality
    assert pos == len(data)


class Listener:
    def __init__(self, port, slow=False):
        self.sock = socket.create_connection(('127.0.0.1', port), timeout=3)
        self.sock.settimeout(None)
        if slow:
            self.sock.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 4096)
        self.link = Link(self.sock)
        self.samples = defaultdict(list)
        self.anomalies, self.disconnected = [], None
        self.active = threading.Event()
        self.done = threading.Event()
        self.thread = threading.Thread(target=self.run, args=(slow,), daemon=True)
        self.link.u(0x07)
        self.thread.start()
        assert self.active.wait(4), 'STARTDT was not confirmed'

    def run(self, slow):
        try:
            while not self.done.is_set():
                if not select.select([self.sock], [], [], .10)[0]:
                    continue
                msg = self.link.receive()
                if msg == 0x0b:
                    self.active.set()
                if not isinstance(msg, bytes) or msg[2] != 3:
                    continue
                now = time.monotonic()
                for address, value, quality in objects(msg):
                    if quality:
                        self.anomalies.append((address, quality))
                    self.samples[address].append((value, now))
                if slow:
                    self.done.wait(.40)  # about 2.5 I frames/s; acknowledgements really lag
        except (EOFError, OSError, AssertionError, ValueError) as error:
            if not self.done.is_set():
                self.disconnected = (type(error).__name__, repr(error))

    def close(self):
        self.done.set()
        try:
            self.sock.shutdown(socket.SHUT_RDWR)
        except OSError:
            pass
        self.thread.join(3)
        self.sock.close()


def full_readback(port, fleet, truth, timeout=50):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        with socket.create_connection(('127.0.0.1', port), timeout=3) as sock:
            link = Link(sock, deadline)
            link.u(0x07)
            while link.receive() != 0x0b:
                pass
            while time.monotonic() < deadline:
                link.send(asdu(100, 1, 6, 1, bytes.fromhex('00000014')))
                report = dict(points=0, staleAnalog=0, staleDigital=0, invalid=0)
                seen = set()
                while True:
                    msg = link.receive()
                    if not isinstance(msg, bytes):
                        continue
                    kind, _, cause = msg[:3]
                    if kind == 100 and cause == 0x47:
                        break
                    if kind == 100 and cause == 10:
                        report['points'] = len(seen)
                        return report
                    if cause != 20:
                        continue
                    for address, value, quality in objects(msg):
                        assert 1 <= address <= fleet.count and address not in seen, address
                        seen.add(address)
                        if quality:
                            report['invalid'] += 1
                        if address not in truth:
                            ca, local = (address-1)//fleet.rows+1, (address-1)%fleet.rows+1
                            expected = source_value(ca, local, 1, fleet.rows)
                        else:
                            expected = truth[address]
                        if value != expected:
                            report['staleAnalog' if address % 3 == 0 else 'staleDigital'] += 1
                time.sleep(.25)
    raise TimeoutError('post-load GI remained busy')


def percentile(values, ratio):
    if not values:
        return None
    s = sorted(values)
    return round(s[min(len(s)-1, int((len(s)-1)*ratio))]*1000, 2)


def compare(listener, expected):
    totals = dict(expectedAnalog=0, expectedDigital=0, receivedAnalog=0, receivedDigital=0,
                  wrongDigitalSequences=0, staleAnalogFinal=0, staleDigitalFinal=0,
                  unsent=0, unexpected=0, nonForwardedAnalogSamples=0,
                  digitalCountShortfall=0, analogMatched=0, digitalMatched=0)
    delays_analog, delays_digital = [], []
    for address, series in expected.items():
        digital = address % 3 != 0
        cat = 'Digital' if digital else 'Analog'
        sent = [(v, t) for v, t in series if t is not None]
        totals['unsent'] += len(series)-len(sent)
        got = listener.samples.get(address, [])
        totals['expected'+cat] += len(sent)
        totals['received'+cat] += len(got)
        if not sent:
            continue
        if not got or got[-1][0] != sent[-1][0]:
            totals['stale'+cat+'Final'] += 1
        if digital:
            exact = [v for v, _ in got] == [v for v, _ in sent]
            totals['digitalCountShortfall'] += max(0, len(sent)-len(got))
            if not exact:
                totals['wrongDigitalSequences'] += 1
            else:
                totals['digitalMatched'] += len(sent)
                delays_digital.extend(r[1]-s[1] for r, s in zip(got, sent))
        else:
            sent_by_value = dict(sent)
            received_values = set()
            for v, t in got:
                if v in sent_by_value and v not in received_values:
                    delays_analog.append(t-sent_by_value[v])
                    received_values.add(v)
                else:
                    totals['unexpected'] += 1
            totals['analogMatched'] += len(received_values)
            totals['nonForwardedAnalogSamples'] += len(sent)-len(received_values)
    totals['unexpected'] += sum(len(v) for a, v in listener.samples.items() if a not in expected)
    totals.update(digitalP95ms=percentile(delays_digital,.95), analogP95ms=percentile(delays_analog,.95),
                  digitalP99ms=percentile(delays_digital,.99), analogP99ms=percentile(delays_analog,.99),
                  qualityAnomalies=len(listener.anomalies), disconnect=listener.disconnected)
    return totals


def tcp_peak(port, done, out):
    # Sample kernel Send-Q for accepted export sockets; this is not the application queue.
    while not done.is_set():
        result = subprocess.run(['ss','-tn','sport','=',f':{port}'], check=False,
                                capture_output=True, text=True)
        for row in result.stdout.splitlines()[1:]:
            f = row.split()
            if len(f) < 5 or f[0] != 'ESTAB':
                continue
            peer = f[-1].rsplit(':',1)[-1]
            out[peer] = max(out.get(peer,0), int(f[2]))
        done.wait(.15)


def trial(port, fleet, truth, counter, rate, seconds, slow, burst, unique=False,
          recovery_seconds=180, require_closure=False, require_wide_events=False):
    station_count = (fleet.count+fleet.rows-1)//fleet.rows
    fast = Listener(port)
    lagged = Listener(port, slow=True) if slow else None
    peak, monitor_done = {}, threading.Event()
    monitor = threading.Thread(target=tcp_peak, args=(port,monitor_done,peak),daemon=True)
    monitor.start()
    expected, samples_sent = defaultdict(list), queue.Queue()
    tick = .10
    ticks = 1 if burst else int(seconds/tick)
    created = 0
    max_jobs = 0
    peak_by_kind = {}
    start = time.monotonic()+.3
    try:
        for step in range(ticks):
            due = start + step*tick
            time.sleep(max(0, due-time.monotonic()))
            scheduled = int(rate*tick*(step+1)) if not burst else rate
            grouped = defaultdict(list)
            for i in range(scheduled-created):
                n = counter + created
                ca = (i if unique else n) % station_count + 1
                per_station = n//station_count
                cap = min(fleet.rows, fleet.count - (ca-1)*fleet.rows)
                # Exercise a rotating hot window and repeated changes per address.
                local = ((i//station_count) % cap)+1 if unique else (per_station % min(cap, 177))+1
                address = (ca-1)*fleet.rows+local
                kind = 13 if address % 3 == 0 else 1
                if kind == 13:
                    value = 4000000+n
                else:
                    value = 1-int(truth.get(address,source_value(ca,local,1,fleet.rows)))
                truth[address] = value
                record = [value, None]
                expected[address].append(record)
                grouped[ca].append((kind,local,record))
                created += 1
            # Preserve frame order within the point/type; every station has a single writer.
            with fleet.lock:
                writers = {ca: fleet.stations.get(ca) for ca in grouped}
            for ca, events in grouped.items():
                station = writers[ca]
                if station is not None:
                    station.jobs.put_nowait((due,events,samples_sent))
                    max_jobs = max(max_jobs,station.jobs.qsize())
        drain_until = time.monotonic()+(recovery_seconds if unique and require_wide_events else 10)
        last_count, last_change = -1, time.monotonic()
        while time.monotonic()<drain_until:
            observed = sum(map(len, fast.samples.copy().values()))
            pending = any(r[1] is None for series in expected.values() for r in series)
            if observed != last_count:
                last_count, last_change = observed, time.monotonic()
            if not pending and not burst and time.monotonic()-last_change >= 2:
                break
            if fast.disconnected or observed>=created:
                break
            if not pending and unique and require_wide_events and time.monotonic()-last_change>=5:
                break
            time.sleep(.2)
    finally:
        monitor_done.set()
        monitor.join()
        peak_by_kind['fast'] = peak.get(str(fast.sock.getsockname()[1]),0)
        if lagged:
            peak_by_kind['slow'] = peak.get(str(lagged.sock.getsockname()[1]),0)
            lagged.close()
        fast.close()
    sends = []
    while not samples_sent.empty():
        sends.append(samples_sent.get_nowait())
    first = min((r[1] for series in expected.values() for r in series if r[1] is not None),default=start)
    last = max((done for _,done,_ in sends),default=start)
    report = dict(stage='burst' if burst else 'steady', offered=created,
                  uniqueAddresses=len(expected), profile='wide' if unique else 'hot',
                  targetPerSecond=rate if not burst else None, slow=slow,
                  sourceSent=sum(n for _,_,n in sends), sourceDuration=round(last-first,3),
                  offeredBuckets=ticks, stationQueueJobsPeak=max_jobs, tcpSendQueueBytesPeak=peak_by_kind,
                  fast=compare(fast,expected), slowDisconnected=lagged.disconnected if lagged else None,
                  slowReceived=sum(map(len,lagged.samples.values())) if lagged else None,
                  slowObservedQualityAnomalies=len(lagged.anomalies) if lagged else None)
    print(json.dumps(report),flush=True)
    recovery_start=time.monotonic()
    deadline=recovery_start+(recovery_seconds if unique else 40)
    attempts=0
    while True:
        attempts+=1
        try:
            # Allow one full snapshot to finish while the last recovery frames
            # and live data share the window. Never splice multiple GI replies.
            attempt_seconds=60 if unique else 12
            snapshot=full_readback(port,fleet,truth,min(attempt_seconds,max(1,deadline-time.monotonic())))
        except (OSError,EOFError) as error:
            snapshot=dict(error=repr(error))
        complete=(snapshot.get('points')==fleet.count and not any(snapshot.get(k)
            for k in ('staleAnalog','staleDigital','invalid')))
        if complete or time.monotonic()>=deadline:
            break
        time.sleep(.5)
    print(json.dumps(dict(stage='readback',label=rate,slow=slow,burst=burst,
        complete=complete, attempts=attempts,
        secondsAfterStream=round(time.monotonic()-recovery_start,3),
        secondsAfterSource=round(time.monotonic()-last,3), **snapshot)),flush=True)
    if require_closure:
        f=report['fast']
        assert report['sourceSent']==created and complete, (report, snapshot)
        if not unique or require_wide_events:
            assert not any(f[k] for k in ('disconnect','wrongDigitalSequences','unexpected','qualityAnomalies')), report
            if not burst:
                assert not f['nonForwardedAnalogSamples'], report
    return counter+created


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--points',type=int,default=200000)
    p.add_argument('--per-channel',type=int,default=5000)
    p.add_argument('--rates',type=int,nargs='+',default=[500,2000,5000])
    p.add_argument('--seconds',type=int,default=12)
    p.add_argument('--burst',type=int,default=20000)
    p.add_argument('--single-group',action='store_true')
    p.add_argument('--full-burst',action='store_true')
    p.add_argument('--burst-only',action='store_true')
    p.add_argument('--hot-repeats',type=int,default=1)
    p.add_argument('--recovery-seconds',type=int,default=180)
    p.add_argument('--require-closure',action='store_true')
    p.add_argument('--require-wide-events',action='store_true',
                   help='Require exact spontaneous digital sequences before any recovery GI')
    args = p.parse_args()
    if args.require_wide_events:
        args.full_burst = args.require_closure = True
    assert 2 <= args.per_channel <= 10000 and 2 <= (args.points+args.per_channel-1)//args.per_channel <= 100
    progress = []
    fleet = Fleet(args.points,args.per_channel)
    with tempfile.TemporaryDirectory(prefix='forward-change-rate-') as name:
        input_port=fleet.server_address[1]
        port, output = available_port(), available_port()
        while output==port:
            output=available_port()
        with (Path(name)/'service.log').open('wb') as log:
            try:
                platform=subprocess.Popen([str(PLATFORM),'--forward-local','--data-dir',name,
                    '--port',str(port),'--origin',ORIGIN],stdout=log,stderr=log)
                progress.append(platform)
                wait_for(lambda:owns_listener(platform.pid,port),timeout=90)
                runtime_sock=Path(name)/'runtime.sock'
                forward=subprocess.Popen([str(FORWARD),'--local-runtime-socket',str(runtime_sock)],
                    stdout=log,stderr=log)
                progress.append(forward)
                wait_for(runtime_sock.exists)
                h={'Origin':ORIGIN,'Content-Type':'application/json'}
                status,headers,data=call(port,'POST','/api/v1/auth/login',
                    {'schemaVersion':'1','username':'admin','password':'admin123'},h)
                assert status==200
                h['Cookie']=next(v.split(';',1)[0] for k,v in headers if k.lower()=='set-cookie' and v.split(';',1)[0].split('=',1)[1])
                h['X-CSRF-Token']=json.loads(data)['csrfToken']
                config=configured(args.points,args.per_channel,input_port,output)
                config['destinations'][0]['independentSessions']=not args.single_group
                begin=time.monotonic()
                status,_,data=call(port,'POST',API+'apply',{'schemaVersion':1,'expectedGeneration':'0','configuration':config},h)
                assert status==200,(status,data[:500])
                print(json.dumps(dict(stage='published',points=args.points,channels=len(config['channels']),
                    independentSessions=not args.single_group, seconds=round(time.monotonic()-begin,3))),flush=True)
                del config
                print(json.dumps(dict(stage='baseline',**probe(output,args.points,args.per_channel,1,begin,time.monotonic()+190))),flush=True)
                expected_stations=(args.points+args.per_channel-1)//args.per_channel
                wait_for(lambda:len(fleet.stations)==expected_stations,timeout=15)
                truth, counter = fleet.device_values, 0
                # Single normal receiver baseline, then identical offered load with a slow peer.
                for rate in ([] if args.burst_only else args.rates):
                    counter=trial(output,fleet,truth,counter,rate,args.seconds,False,False,
                                  require_closure=args.require_closure)
                    counter=trial(output,fleet,truth,counter,rate,args.seconds,True,False,
                                  require_closure=args.require_closure)
                for _ in range(args.hot_repeats):
                    counter=trial(output,fleet,truth,counter,args.burst,0,True,True,
                                  require_closure=args.require_closure)
                if args.full_burst:
                    trial(output,fleet,truth,counter,args.points,0,True,True,unique=True,
                          recovery_seconds=args.recovery_seconds,require_closure=args.require_closure,
                          require_wide_events=args.require_wide_events)
                health=http.client.HTTPConnection('127.0.0.1',port,timeout=12)
                try:
                    health.request('GET',API+'status',headers={'Cookie':h['Cookie']})
                    response=health.getresponse()
                    status,summary=response.status,json.loads(response.read())
                except OSError as error:
                    status,summary=None,{'error':repr(error)}
                finally:
                    health.close()
                print(json.dumps(dict(stage='end',status=status,summary=summary,sourceErrors=fleet.errors)),flush=True)
                if args.require_closure:
                    assert status==200 and summary.get('runtimeState')=='running',summary
                if args.require_wide_events:
                    assert not fleet.errors and len(fleet.stations)==expected_stations, fleet.errors
            except Exception:
                log.flush()
                print((Path(name)/'service.log').read_text(errors='replace')[-4000:],flush=True)
                raise
            finally:
                for proc in reversed(progress):
                    stop(proc)
                fleet.close()


if __name__=='__main__':
    main()
