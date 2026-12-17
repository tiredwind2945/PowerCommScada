#!/usr/bin/env python3
"""Independent IEC 104 SOE acceptance with isolated, loopback-only peers."""
import argparse
from collections import defaultdict
from datetime import datetime, timedelta, timezone
import json
import os
from pathlib import Path
import queue
import select
import socket
import socketserver
import sqlite3
import struct
import subprocess
import tempfile
import threading
import time
from urllib.parse import urlencode

from local_forward_first_values import API, Link, asdu, configured, ioa, le16
from local_forward_http_integration import owns_listener, wait_for
from local_forward_performance import FORWARD, ORIGIN, PLATFORM, available_port, call, stop

ORIGIN_TIME = datetime(2026, 12, 17, 1, 23, 0, tzinfo=timezone.utc)


def clock(ms):
    t = ORIGIN_TIME + timedelta(milliseconds=ms)
    return le16(t.second * 1000 + t.microsecond // 1000) + bytes(
        (t.minute, t.hour, t.day | t.isoweekday() << 5, t.month, t.year - 2000))


def stamp(raw):
    ms, minute, hour, day, month, year = struct.unpack('<HBBBBB', raw)
    t = datetime(2000 + year, month, day & 31, hour, minute, tzinfo=timezone.utc)
    return int((t - ORIGIN_TIME).total_seconds()) * 1000 + ms


def object_body(io, value, ms):
    return ioa(io) + bytes((value,)) + clock(ms)


class Fleet(socketserver.ThreadingTCPServer):
    daemon_threads = True

    def __init__(self, mixed):
        self.mixed = mixed
        self.gi_count = defaultdict(int)
        super().__init__(('127.0.0.1', 0), Station)
        self.sessions = {}
        self.truth = {1: (0, 0), 2: (1, 0)}
        self.errors = []
        self.closed = []

    def session(self, ca):
        return self.sessions.get(ca)


class Station(socketserver.BaseRequestHandler):
    def handle(self):
        self.link = Link(self.request)
        self.request.settimeout(12)
        self.jobs = queue.Queue()
        self.pending_frames = queue.Queue()
        self.ca = None
        try:
            while True:
                if self.ca:
                    try:
                        batch = self.jobs.get_nowait()
                    except queue.Empty:
                        pass
                    else:
                        if isinstance(batch, bytes):
                            self.link.send(batch)
                            continue
                        for offset in range(0, len(batch), 22):
                            while (self.link.tx-self.link.acked) % 32768 >= 8:
                                msg = self.link.receive()
                                if isinstance(msg, bytes):
                                    self.pending_frames.put(msg)
                            items = batch[offset:offset+22]
                            self.link.send(asdu(29+self.ca, len(items), 3, self.ca,
                                b''.join(object_body(1, value, ms) for value, ms in items)))
                        continue
                try:
                    msg = self.pending_frames.get_nowait()
                except queue.Empty:
                    if not select.select([self.request], [], [], .005)[0]:
                        continue
                    msg = self.link.receive()
                if msg == 0x07:
                    self.link.u(0x0b)
                elif isinstance(msg, bytes) and msg[0] == 100:
                    ca = int.from_bytes(msg[4:6], 'little')
                    assert ca in (1, 2)
                    self.link.send(asdu(100, 1, 7, ca, msg[6:]))
                    self.server.gi_count[ca] += 1
                    if self.server.mixed:
                        self.link.send(asdu(2*ca-1, 1, 20, ca, ioa(1) + bytes((self.server.truth[ca][0],))))
                    else:
                        self.link.send(asdu(29+ca, 1, 20, ca, object_body(1, *self.server.truth[ca])))
                    self.link.send(asdu(100, 1, 10, ca, msg[6:]))
                    self.ca = ca
                    self.server.sessions[ca] = self
        except (EOFError, OSError) as error:
            self.server.closed.append((self.ca, repr(error)))
        except BaseException as error:
            self.server.errors.append(repr(error))
        finally:
            if self.server.sessions.get(self.ca) is self:
                self.server.sessions.pop(self.ca)


class Receiver:
    def __init__(self, port):
        self.socket = socket.create_connection(('127.0.0.1', port), timeout=5)
        self.link = Link(self.socket)
        self.samples = defaultdict(list)
        self.gi = {}
        self.gi_types = {}
        self.jobs = queue.Queue()
        self.stopping = False
        self.error = None
        self.active = threading.Event()
        self.link.u(0x07)
        self.worker = threading.Thread(target=self.run, daemon=True)
        self.worker.start()
        assert self.active.wait(5)

    def run(self):
        try:
            while not self.stopping:
                try:
                    gi = self.jobs.get_nowait()
                except queue.Empty:
                    gi = None
                if gi:
                    self.link.send(asdu(100, 1, 6, 1, bytes.fromhex('00000014')))
                if not select.select([self.socket], [], [], .015)[0]:
                    continue
                msg = self.link.receive()
                if msg == 0x0b:
                    self.active.set()
                    continue
                if not isinstance(msg, bytes):
                    continue
                kind, vsq, reason = msg[:3]
                if kind == 100:
                    if reason in (7, 0x47):
                        self.gi = {}
                        self.gi_types = {}
                    if reason in (10, 0x47):
                        self.gi_result = reason
                        self.finished_gi.set()
                    continue
                if kind not in (1, 3, 30, 31):
                    continue
                pos, io = 6, 0
                for index in range(vsq & 127):
                    if index == 0 or not vsq & 128:
                        io = int.from_bytes(msg[pos:pos+3], 'little')
                        pos += 3
                    else:
                        io += 1
                    value = msg[pos] & (1 if kind in (1, 30) else 3)
                    assert msg[pos] & 0xf0 == 0, msg.hex()
                    pos += 1
                    ms = None
                    if kind in (30, 31):
                        ms = stamp(msg[pos:pos+7])
                        pos += 7
                    if reason == 3 and ms is not None:
                        self.samples[io].append((value, ms))
                    if reason == 20:
                        self.gi[io] = value
                        self.gi_types[io] = kind
                assert pos == len(msg)
        except BaseException as error:
            if not self.stopping:
                self.error = repr(error)

    def snapshot(self, expected):
        end = time.monotonic()+12
        while time.monotonic() < end:
            self.finished_gi = threading.Event()
            self.jobs.put(True)
            assert self.finished_gi.wait(5), self.error
            if self.gi_result == 10:
                assert self.gi == expected, (self.gi, expected)
                return
            time.sleep(.15)
        raise AssertionError('snapshot never ready')

    def close(self):
        self.stopping = True
        try:
            self.socket.shutdown(socket.SHUT_RDWR)
        except OSError:
            pass
        self.worker.join(4)
        self.socket.close()


def verify(limit, require_gaps, mixed, restart, disk_load):
    processes, receivers = [], []
    with Fleet(mixed) as fleet, tempfile.TemporaryDirectory(prefix='forward-soe-') as work:
        thread = threading.Thread(target=fleet.serve_forever, daemon=True)
        thread.start()
        try:
            port, target = available_port(), available_port()
            while port == target:
                target = available_port()
            with (Path(work)/'service.log').open('wb') as log:
                platform = subprocess.Popen([str(PLATFORM), '--forward-local', '--data-dir', work,
                    '--port', str(port), '--origin', ORIGIN], stdout=log, stderr=log)
                processes.append(platform)
                wait_for(lambda: owns_listener(platform.pid, port), timeout=30)
                sock = Path(work)/'runtime.sock'
                forward_args = [str(PLATFORM), '--forward-local-control-runtime', str(sock)] if restart else [
                    str(FORWARD), '--local-runtime-socket', str(sock)]
                processes.append(subprocess.Popen(forward_args, stdout=log, stderr=log))
                wait_for(sock.exists)
                headers = {'Origin': ORIGIN, 'Content-Type': 'application/json'}
                status, hs, data = call(port, 'POST', '/api/v1/auth/login',
                    {'schemaVersion': '1', 'username': 'admin', 'password': 'admin123'}, headers)
                assert status == 200
                headers['Cookie'] = next(v.split(';',1)[0] for k,v in hs if k.lower() == 'set-cookie' and v.split(';',1)[0].split('=',1)[1])
                headers['X-CSRF-Token'] = json.loads(data)['csrfToken']

                def api(path):
                    status, _, data = call(port, 'GET', API+path, headers=headers)
                    assert status == 200, (status, data)
                    return json.loads(data)

                def pending_events(after, end):
                    result = []
                    while after < end:
                        response = api('events?'+urlencode({'epoch': epoch, 'after': after}))
                        page = response['points']
                        if not page:
                            break
                        assert int(page[0]['sequence']) == after+1
                        result.extend(page)
                        after = int(page[-1]['sequence'])
                    assert len(result) and int(result[-1]['sequence']) == end
                    assert len({e['current']['eventId'] for e in result}) == len(result)
                    return result

                config = configured(2, 1, fleet.server_address[1], target)
                points = {p['id']: p for p in config['points']}
                config['destinations'][0]['independentSessions'] = True
                config['destinations'][0]['maximumConnections'] = 4
                for mapping in config['mappings']:
                    ca = mapping['address']
                    point = points[mapping['pointId']]
                    point['type'] = 'single_point' if ca == 1 else 'double_point'
                    point['typeId'] = mapping['typeId'] = 29+ca
                status, _, data = call(port, 'POST', API+'apply',
                    {'schemaVersion': 1, 'expectedGeneration': '0', 'configuration': config}, headers)
                assert status == 200, data
                wait_for(lambda: api('status')['runtimeState']=='running', timeout=15)
                wait_for(lambda: all(fleet.session(i) for i in (1, 2)))
                master = Receiver(target)
                receivers.append(master)
                master.snapshot({1: 0, 2: 1})
                if mixed:
                    assert master.gi_types == {1: 1, 2: 3}, master.gi_types
                    assert dict(fleet.gi_count) == {1: 1, 2: 1}, dict(fleet.gi_count)
                    # Same IOA but untimed spontaneous is not the GI alias.
                    fleet.session(1).jobs.put(asdu(1, 1, 3, 1, ioa(1) + b'\x01'))
                    time.sleep(.1)
                    master.snapshot({1:0, 2:1})
                    assert not master.samples
                epoch = api('status')['buffers']['soeEpoch']

                def emit(ca, items):
                    fleet.truth[ca] = items[-1]
                    fleet.session(ca).jobs.put(items)

                # Adjacent repeated values at different times are distinct source
                # events. Pack many objects per ASDU to exercise receive credits.
                expected = {ca: [(ca-1+(i//2)%2, i+1000*ca) for i in range(limit)] for ca in (1, 2)}
                for ca, items in expected.items():
                    emit(ca, items)
                try:
                    wait_for(lambda: all(len(master.samples[i]) >= limit for i in (1, 2)), timeout=10)
                except AssertionError:
                    print('online baseline counts', {i: len(master.samples[i]) for i in (1,2)}, api('status'), flush=True)
                    raise
                assert dict(master.samples) == expected and not master.error
                wait_for(lambda: int(api('status')['buffers']['soeNext']) == 2*limit+1)
                journal = pending_events(0, 2*limit)
                assert [int(e['sequence']) for e in journal] == list(range(1, 2*limit+1))
                for ca in (1,2):
                    items = [e['current'] for e in journal if e['current']['channelId'] == f'c-{ca:03}']
                    actual = [(int(e['value']['value']) if ca==1 else ('','off','on').index(e['value']['value']),
                        (int(e['sourceTime']['seconds'])-int(ORIGIN_TIME.timestamp()))*1000 + e['sourceTime']['nanos']//1000000) for e in items]
                    assert actual == expected[ca], (ca,len(actual))
                print(json.dumps({'stage':'online','events':2*limit,'exact':True}),flush=True)
                points_by_channel = {p['channelId']: p['id'] for p in config['points']}
                def current(ca):
                    return api('points?'+urlencode({'pointId': points_by_channel[f'c-{ca:03}']}))['points'][0]['current']
                if mixed:
                    try:
                        wait_for(lambda: (current(1) or {}).get('value') == bool(fleet.truth[1][0])
                                 and str((current(2) or {}).get('value')) == str(fleet.truth[2][0]), timeout=15)
                    except AssertionError:
                        print('mixed refresh diagnostics',current(1),current(2),dict(fleet.gi_count),fleet.closed,fleet.errors,api('status'),flush=True)
                        raise
                    assert current(1)['sourceTime'] is None and current(2)['sourceTime'] is None
                    assert all(2 <= fleet.gi_count[i] <= 4 for i in (1,2)), dict(fleet.gi_count)
                    print(json.dumps({'stage':'mixed-reconciliation','requests':dict(fleet.gi_count)}),flush=True)

                # Buffered source has a known unsent suffix; no guess from GI.
                before = 2*limit
                old = fleet.session(1)
                fleet.truth[1] = (1, 10004)
                old.request.shutdown(socket.SHUT_RDWR)
                wait_for(lambda: fleet.session(1) is not None and fleet.session(1) is not old, timeout=10)
                wait_for(lambda: api('status')['runtimeState']=='running', timeout=10)
                buffered = [(0, 10001), (1, 10002), (0, 10003)]
                fleet.session(1).jobs.put(buffered)
                wait_for(lambda: len(master.samples[1]) == limit+3)
                assert master.samples[1][-3:] == buffered
                wait_for(lambda: int(api('status')['buffers']['soeNext']) == before+4)
                assert len(pending_events(before,before+3)) == 3
                master.snapshot({1: 1, 2: fleet.truth[2][0]})
                point_id = next(p["id"] for p in config['points'] if p['channelId']=='c-001')
                replay_current = api('points?'+urlencode({'pointId': point_id}))['points'][0]['current']
                assert replay_current['value'] is True and (replay_current['sourceTime'] is None if mixed else replay_current['sourceTime'].endswith('10.004Z')), replay_current
                source_detail = api('status').get('detail','')
                print(json.dumps({'stage':'source-replay','buffered':3,'currentValuePreserved':True,'runtimeDetail':source_detail},ensure_ascii=False),flush=True)

                # One station does not replay: change the simulated device value
                # while disconnected; its new GI is current state, not history.
                old = fleet.session(2)
                old.request.shutdown(socket.SHUT_RDWR)
                new_value=(3-fleet.truth[2][0], 10100)
                fleet.truth[2] = new_value
                wait_for(lambda: fleet.session(2) is not None and fleet.session(2) is not old, timeout=10)
                wait_for(lambda: api('status')['runtimeState']=='running', timeout=10)
                master.snapshot({1: 1, 2: new_value[0]})
                assert int(api('status')['buffers']['soeNext']) == before+4
                assert master.samples[2] == expected[2]
                missing_detail = api('status').get('detail','')
                print(json.dumps({'stage':'source-no-replay','giOnly':True,'runtimeDetail':missing_detail},ensure_ascii=False),flush=True)
                if require_gaps:
                    assert '采集通道' in missing_detail and 'SOE' in missing_detail, missing_detail
                    source_rows=api('status')['soeContinuity']['channels']
                    assert any(row['kind']=='source' and row['name']=='模拟来源 2'
                               and row['interruptedAt'] and row['resumedAt'] for row in source_rows),source_rows

                # A disconnected master cannot identify a portable APCI resume
                # cursor. The management journal can fill its retained interval.
                master.close()
                receivers.remove(master)
                time.sleep(.25)
                middle = [(1, 11001), (0, 11002), (1, 11003)]
                emit(1, middle)
                wait_for(lambda: int(api('status')['buffers']['soeNext']) == before+7)
                if mixed:
                    wait_for(lambda: current(1)['value'] is True, timeout=10)
                resumed = Receiver(target)
                receivers.append(resumed)
                resumed.snapshot({1: 1, 2: new_value[0]})
                assert not resumed.samples
                recovered = pending_events(before+3,before+6)
                assert len(recovered)==3 and [e['current']['sourceTime']['nanos']//1000000 for e in recovered] == [1,2,3]
                emit(1, [(0, 11004)])
                wait_for(lambda: len(resumed.samples[1]) == 1)
                assert resumed.samples[1] == [(0,11004)]
                receiver_detail = api('status').get('detail','')
                print(json.dumps({'stage':'master-reconnect','retainedCursorRecovery':3,'wireSnapshotOnly':True,
                    'runtimeDetail':receiver_detail},ensure_ascii=False),flush=True)
                if require_gaps:
                    assert '上级接收端' in receiver_detail and '不补发' in receiver_detail, receiver_detail
                    summary=api('status')['soeContinuity']
                    assert summary['storageReady'] and summary['oldestRetainedAt']<=summary['newestRetainedAt']
                    assert any(row['kind']=='receiver' and row['name']==config['destinations'][0]['name']
                               and row['interruptedAt'] and row['resumedAt'] for row in summary['channels']),summary
                    assert recovered[0]['current']['channelName']=='模拟来源 1',recovered[0]
                if require_gaps:
                    spill = 4096-(before+7)+17
                    emit(1, [(i % 2, 13000+i) for i in range(spill)])
                    wait_for(lambda: len(resumed.samples[1])==1+spill, timeout=15)
                    wait_for(lambda: int(api('status')['buffers']['soeNext'])==before+8+spill)
                    bounds = api('status')['buffers']
                    end = before+7+spill
                    assert end==4113 and int(bounds['soeDropped'])==0 and int(bounds['soeFirst'])==1, bounds
                    def read_page(after):
                        return api('events?'+urlencode({'epoch':epoch,'after':after}))
                    first=read_page(0)
                    assert len(first['points'])==256 and first['resumeAfter']=='256' and first['hasMore']
                    cursor=int(first['resumeAfter'])
                    tail=pending_events(cursor,end)
                    assert [int(item['sequence']) for item in tail] == list(range(257,end+1))
                    print(json.dumps({'stage':'persistent-capacity','retained':end,'cursor':cursor}),flush=True)
                    if restart:
                        resumed.close()
                        receivers.remove(resumed)
                        old=processes.pop()
                        old.kill()
                        assert old.wait(timeout=6)<0
                        processes.append(subprocess.Popen(forward_args,stdout=log,stderr=log))
                        wait_for(lambda: owns_listener(processes[-1].pid,target) or os.path.exists(str(sock)),
                                 timeout=10)
                        def reconciled():
                            status, _, body = call(port,'POST',API+'retry',{'schemaVersion':1},headers)
                            return status==200 and json.loads(body)['generation']=='1'
                        wait_for(reconciled,timeout=18)
                        wait_for(lambda: api('status')['runtimeState']=='running',timeout=15)
                        assert api('status')['buffers']['soeEpoch']==epoch
                        assert '非正常退出' in api('status')['detail']
                        assert api('status')['soeContinuity']['uncleanShutdown']
                        after_log=pending_events(cursor,end)
                        assert after_log==tail # stable event ids and content, no replay or skips
                        live=Receiver(target)
                        receivers.append(live)
                        live.snapshot({1:fleet.truth[1][0],2:fleet.truth[2][0]})
                        emit(1,[(1-fleet.truth[1][0],17555)])
                        wait_for(lambda: int(api('status')['buffers']['soeNext'])==end+2)
                        page=read_page(end)
                        assert len(page['points'])==1 and page['resumeAfter']==str(end+1) and not page['hasMore']
                        assert page['points'][0]['current']['eventId'] not in {e['current']['eventId'] for e in tail}
                        print(json.dumps({'stage':'unclean-restart','unchangedEpoch':True,
                            'recovered':len(after_log),'nextNewSequence':end+1}),flush=True)
                        live.close()
                        receivers.remove(live)
                        stop(processes.pop())
                        # Age only the first 128 rows in the stopped, synthetic
                        # database, keeping the rest inside the 7-day budget.
                        with sqlite3.connect(Path(work)/'runtime.sock.soe.sqlite') as db:
                            db.execute('UPDATE events SET received_ms=? WHERE seq<=128',
                                       (int(time.time()*1000)-8*86400000,))
                        processes.append(subprocess.Popen(forward_args,stdout=log,stderr=log))
                        wait_for(reconciled,timeout=18)
                        wait_for(lambda: api('status')['runtimeState']=='running',timeout=15)
                        bounds=api('status')['buffers']
                        assert bounds['soeEpoch']==epoch and bounds['soeFirst']=='129' and bounds['soeDropped']=='128',bounds
                        expired, _, data=call(port,'GET',API+'events?'+urlencode({'epoch':epoch,'after':0}),headers=headers)
                        assert expired==409 and json.loads(data)['code']=='RESYNC_REQUIRED',(expired,data)
                        retained=read_page(128)
                        assert retained['points'][0]['sequence']=='129' and retained['resumeAfter']=='384'
                        print(json.dumps({'stage':'retention-expiry','dropped':128,'cursorStatus':expired}),flush=True)
                        summary=api('status')['soeContinuity']
                        assert summary['oldestRetainedAt']<=summary['newestRetainedAt'] and summary['storageReady']
                        # Real non-acknowledging upper IEC104 session, in parallel with
                        # an active receiver. Never use the actual installation's ports.
                        baseline=end+1
                        good=Receiver(target)
                        receivers.append(good)
                        with socket.create_connection(('127.0.0.1',target),timeout=5) as stalled:
                            stalled.setsockopt(socket.SOL_SOCKET,socket.SO_RCVBUF,4096)
                            start=Link(stalled,time.monotonic()+5)
                            start.u(0x07)
                            assert start.receive()==0x0b
                            # No further reads or APCI acknowledgements from this peer.
                            emit(1,[(i%2,18000+i) for i in range(1200)])
                            wait_for(lambda: len(good.samples[1])==1200,timeout=15)
                            def stalled_gap():
                                return next((row for row in api('status')['soeContinuity']['channels']
                                    if row['kind']=='receiver' and row['resumedAt'] is None),None)
                            wait_for(stalled_gap,timeout=27)
                            assert stalled_gap()['name']==config['destinations'][0]['name']
                            wait_for(lambda:int(api('status')['buffers']['soeNext'])==baseline+1201)
                            assert int(api('status')['buffers']['soeRejected'])==0
                            assert len(pending_events(baseline,baseline+1200))==1200
                        print(json.dumps({'stage':'slow-receiver-gap','otherwiseDelivered':1200,
                            'journalRetained':1200}),flush=True)
                        good.close()
                        receivers.remove(good)
                        stop(processes.pop())
                        db_path=Path(work)/'runtime.sock.soe.sqlite'
                        # Cap only the temporary Forward process's file size; never
                        # fill the host filesystem. A pre-existing journal prefix must
                        # survive write refusal, while live forwarding keeps working.
                        cap=db_path.stat().st_size
                        processes.append(subprocess.Popen(
                            ['bash','-c','trap "" XFSZ; limit="$1"; shift; exec prlimit --fsize="$limit" -- "$@"',
                             'isolated-forward',str(cap),*forward_args],stdout=log,stderr=log))
                        wait_for(reconciled,timeout=18)
                        wait_for(lambda:api('status')['runtimeState']=='running',timeout=15)
                        good=Receiver(target)
                        receivers.append(good)
                        assert api('status')['soeContinuity']['storageReady']
                        emit(1,[(i%2,21000+i) for i in range(1800)])
                        wait_for(lambda:len(good.samples[1])==1800,timeout=16)
                        wait_for(lambda:not api('status')['soeContinuity']['storageReady'],timeout=10)
                        interrupted=api('status')['buffers']
                        assert int(interrupted['soeRejected'])>0 and interrupted['soeEpoch']==epoch,interrupted
                        unavailable,_,failure=call(port,'GET',API+'events?'+urlencode({'epoch':epoch,'after':128}),headers=headers)
                        assert unavailable==503 and json.loads(failure)['code']=='SOE_STORAGE_UNAVAILABLE',failure
                        good.close()
                        receivers.remove(good)
                        stop(processes.pop())
                        processes.append(subprocess.Popen(forward_args,stdout=log,stderr=log))
                        wait_for(reconciled,timeout=18)
                        wait_for(lambda:api('status')['runtimeState']=='running',timeout=15)
                        assert api('status')['soeContinuity']['storageReady']
                        assert read_page(128)['points']==retained['points']
                        print(json.dumps({'stage':'storage-write-refused','retainedPrefixIntact':True,
                            'otherwiseDelivered':1800,'historyHttpStatus':unavailable}),flush=True)
                        stop(processes.pop())
                        db_path.rename(db_path.with_suffix('.previous'))
                        processes.append(subprocess.Popen(forward_args,stdout=log,stderr=log))
                        wait_for(reconciled,timeout=18)
                        wait_for(lambda:api('status')['runtimeState']=='running',timeout=15)
                        fresh=api('status')
                        assert fresh['buffers']['soeEpoch']!=epoch and fresh['soeContinuity']['oldestRetainedAt'] is None
                        expired,_,failure=call(port,'GET',API+'events?'+urlencode({'epoch':epoch,'after':0}),headers=headers)
                        assert expired==409 and json.loads(failure)['code']=='RESYNC_REQUIRED',failure
                        print(json.dumps({'stage':'new-journal','oldCursorStatus':expired}),flush=True)
                if disk_load:
                    receiver = receivers[-1]
                    start_cursor=int(api('status')['buffers']['soeNext'])-1
                    last_sequence=start_cursor
                    initial_counts={ca:len(receiver.samples[ca]) for ca in (1,2)}
                    started=time.monotonic()
                    # Bounded device bursts; do not claim this is a sustained rate.
                    for offset in range(0,disk_load,4000):
                        wave=min(4000,disk_load-offset)
                        for ca in (1,2):
                            length=(wave+2-ca)//2
                            initial=fleet.truth[ca][0]
                            emit(ca,[(ca-1+((initial-(ca-1)+i+1)%2),20000+offset+i)
                                     for i in range(length)])
                        last_sequence+=wave
                        wait_for(lambda: int(api('status')['buffers']['soeNext'])==last_sequence+1,timeout=25)
                    wait_for(lambda: sum(len(receiver.samples[i])-initial_counts[i] for i in (1,2))==disk_load,timeout=15)
                    records=pending_events(start_cursor,last_sequence)
                    assert [int(row['sequence']) for row in records]==list(range(start_cursor+1,last_sequence+1))
                    assert api('status')['buffers']['soeRejected']=='0'
                    print(json.dumps({'stage':'disk-load','committed':len(records),'seconds':round(time.monotonic()-started,3),
                        'fileBytes':(Path(work)/'runtime.sock.soe.sqlite').stat().st_size}),flush=True)
                assert not fleet.errors, fleet.errors
        except Exception:
            print((Path(work)/'service.log').read_text(errors='replace')[-2500:],flush=True)
            raise
        finally:
            for receiver in receivers:
                receiver.close()
            for process in reversed(processes):
                stop(process)
            fleet.shutdown()
            thread.join()


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--per-source', type=int, default=600)
    parser.add_argument('--require-gaps', action='store_true')
    parser.add_argument('--mixed', action='store_true', help='TI1/TI3 GI with TI30/TI31 spontaneous')
    parser.add_argument('--restart', action='store_true', help='Exercise SIGKILL recovery with the composed Forward runtime')
    parser.add_argument('--disk-load',type=int,default=0,help='Additional SOE committed/readback benchmark')
    args = parser.parse_args()
    assert 4 <= args.per_source <= 1900
    assert not (args.restart and args.disk_load)
    assert args.disk_load == 0 or 4 <= args.disk_load <= 60000 and args.disk_load%2==0
    verify(args.per_source, args.require_gaps, args.mixed, args.restart, args.disk_load)
