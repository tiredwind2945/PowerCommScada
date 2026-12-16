#!/usr/bin/env python3
"""Isolated local profile HTTP integration; no existing service is used."""
import hashlib
import base64
import http.client
import json
import os
from pathlib import Path
import signal
import socket
import sqlite3
import struct
import subprocess
import tempfile
import time
import uuid
from urllib.parse import urlencode

ROOT = Path(__file__).resolve().parents[2]
PLATFORM = Path(os.environ.get('FORWARD_LOCAL_PLATFORM', ROOT / '.build/linux/server/app/powercommscada-server'))
FORWARD = Path(os.environ.get('FORWARD_LOCAL_FORWARD', ROOT / '.build/linux/server/forward/powercomm-forwarderd'))
DEVICE = Path(os.environ.get('FORWARD_LOCAL_DEVICE', ROOT / '.build/linux/tests/forward/powercommforwarder_local_iec104_fixture'))
ORIGIN = 'https://local.example'


def owns_listener(pid, port):
    inodes = set()
    try:
        for fd in Path(f'/proc/{pid}/fd').iterdir():
            try:
                target = os.readlink(fd)
                if target.startswith('socket:['):
                    inodes.add(target[8:-1])
            except OSError:
                pass
        for line in Path('/proc/net/tcp').read_text().splitlines()[1:]:
            fields = line.split()
            if int(fields[1].split(':')[1], 16) == port and fields[3] == '0A' and fields[9] in inodes:
                return True
    except (OSError, ValueError):
        pass
    return False


def request(port, method, path, data=b'', headers=None):
    conn = http.client.HTTPConnection('127.0.0.1', port, timeout=30)
    conn.request(method, path, body=data, headers=headers or {})
    response = conn.getresponse()
    result = response.status, response.getheaders(), response.read()
    conn.close()
    return result


def wait_for(predicate, timeout=15):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if predicate():
            return
        time.sleep(.05)
    raise AssertionError('timed out waiting for isolated service')


def stop(process):
    if process is not None and process.poll() is None:
        process.send_signal(signal.SIGTERM)
        try:
            process.wait(timeout=10)
        except subprocess.TimeoutExpired:
            process.kill()
            process.wait(timeout=5)


def main():
    import websocket
    platform = forward = device = udp = None
    with tempfile.TemporaryDirectory(prefix='forward-local-http-') as data:
        try:
            probe = socket.socket()
            probe.bind(('127.0.0.1', 0))
            port = probe.getsockname()[1]
            probe.close()
            platform = subprocess.Popen([str(PLATFORM), '--forward-local', '--data-dir', data,
                                         '--port', str(port), '--origin', ORIGIN],
                                        stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
            wait_for(lambda: owns_listener(platform.pid, port) or platform.poll() is not None)
            if platform.poll() is not None:
                raise AssertionError(platform.stderr.read().decode(errors='replace'))
            assert owns_listener(platform.pid, port)
            endpoint = '/api/forward-local/v1/'
            status, _, _ = request(port, 'GET', endpoint + 'configuration')
            assert status == 401, status
            headers = {'Content-Type': 'application/json', 'Origin': ORIGIN}
            login = json.dumps({'schemaVersion': '1', 'username': 'admin', 'password': 'admin123'}).encode()
            status, response_headers, body = request(port, 'POST', '/api/v1/auth/login', login, headers)
            assert status == 200, (status, body)
            cookies = [value.split(';', 1)[0] for name, value in response_headers if name.lower() == 'set-cookie']
            cookie = next((value for value in cookies if value.split('=', 1)[1]), '')
            if not cookie:
                raise AssertionError('active session cookie missing')
            csrf = json.loads(body)['csrfToken']
            auth = {'Cookie': cookie}
            status, _, body = request(port, 'GET', '/api/v1/web/context', headers=auth)
            assert status == 200, (status, body)
            status, _, _ = request(port, 'POST', '/api/v1/auth/password', b'{}', {**auth,'Origin':ORIGIN,'X-CSRF-Token':csrf,'Content-Type':'application/json'})
            assert status in (404,405), status
            status, _, body = request(port, 'GET', endpoint + 'configuration', headers=auth)
            assert status == 200 and json.loads(body)['generation'] == '0', (status, body)
            # Recovery APIs do not change the active configuration or dispatch.
            writes = {**auth, 'Origin': ORIGIN, 'X-CSRF-Token': csrf, 'Content-Type': 'application/json'}
            source_config = {'schemaVersion': 1, 'channels': [{'id': 'source', 'name': 'source', 'enabled': True, 'protocol': 'iec104', 'address': '127.0.0.1', 'port': 2404, 'commonAddress': 1, 'timeZone': 'UTC'}], 'points': [], 'destinations': [], 'mappings': []}
            raw = b'pointId,name,typeId,ioa,unit\nA,Voltage,13,1,V\n'
            source_file = {'fileId': 'source-file', 'name': 'source.csv', 'format': 'csv', 'contentBase64': base64.b64encode(raw).decode(), 'sha256': hashlib.sha256(raw).hexdigest(), 'sheetName': '', 'headerRow': 1, 'mapping': {}, 'defaults': {}}
            def post_recovery(path, value, extra=None):
                status, _, body = request(port, 'POST', endpoint + path, json.dumps(value).encode(), extra or writes)
                return status, json.loads(body)
            status, parsed = post_recovery('point-table/parse', {'schemaVersion': 1, 'configuration': source_config, 'channelId': 'source', 'file': source_file, 'reimport': True, 'resolutions': {}})
            assert status == 200, (status, parsed)
            candidate = parsed['configuration']; draft_id = str(uuid.uuid4())
            status, saved = post_recovery('draft', {'schemaVersion': 1, 'draftId': draft_id, 'expectedGeneration': '0', 'configuration': candidate})
            assert status == 200, saved
            status, _, body = request(port, 'GET', endpoint + 'drafts', headers=auth)
            assert status == 200 and json.loads(body)['drafts'][0]['draftId'] == draft_id
            assert json.loads(body)['instanceId']
            status, _, body = request(port, 'GET', endpoint + 'draft?' + urlencode({'draftId': draft_id}), headers=auth)
            assert status == 200 and 'configuration' not in json.loads(body)
            status, _, body = request(port, 'GET', endpoint + 'draft?' + urlencode({'draftId': draft_id, 'includeConfiguration': 'true'}), headers=auth)
            assert status == 200 and json.loads(body)['configuration'] == candidate
            assert candidate['channels'][0]['pointTable']['file'] == source_file
            changed = raw.replace(b'Voltage', b'Renamed'); replacement = {**source_file, 'contentBase64': base64.b64encode(changed).decode(), 'sha256': hashlib.sha256(changed).hexdigest()}
            status, merged = post_recovery('point-table/parse', {'schemaVersion': 1, 'configuration': candidate, 'channelId': 'source', 'file': replacement, 'reimport': True, 'resolutions': {}})
            assert status == 200 and merged['configuration']['points'][0]['name'] == 'Renamed', merged
            assert merged['configuration']['points'][0]['id'] == candidate['points'][0]['id']
            discard = {'schemaVersion': 1, 'draftId': draft_id, 'expectedGeneration': '0', 'sha256': saved['draft']['sha256']}
            assert post_recovery('draft/discard', discard, {**writes, 'X-CSRF-Token': 'invalid'})[0] == 403
            assert post_recovery('draft/discard', {**discard, 'sha256': '0' * 64})[0] == 409
            assert post_recovery('draft/discard', discard)[0] == 200
            status, _, body = request(port, 'GET', endpoint + 'drafts', headers=auth)
            assert status == 200 and json.loads(body)['drafts'] == []
            status, _, body = request(port, 'GET', endpoint + 'configuration', headers=auth)
            assert status == 200 and json.loads(body)['generation'] == '0' and json.loads(body)['configuration']['channels'] == []
            sock = Path(data) / 'runtime.sock'
            forward = subprocess.Popen([str(FORWARD), '--local-runtime-socket', str(sock)],
                                       stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
            wait_for(lambda: sock.exists() or forward.poll() is not None)
            if forward.poll() is not None:
                raise AssertionError(forward.stderr.read().decode(errors='replace'))
            config = {'schemaVersion': 1, 'channels': [], 'points': [], 'destinations': [], 'mappings': []}
            config['channels'].append({'id': 'c1', 'name': 'test', 'enabled': False, 'protocol': 'iec104',
                                       'address': '127.0.0.1', 'port': 2404, 'commonAddress': 1, 'timeZone': 'UTC'})
            config['points'].append({'id': 'p1', 'channelId': 'c1', 'name': 'one', 'enabled': False,
                                     'type': 'single_point', 'address': 1, 'typeId': 1})
            payload = json.dumps({'schemaVersion': 1, 'expectedGeneration': '0', 'configuration': config}).encode()
            headers.update(auth)
            status, _, _ = request(port, 'POST', endpoint + 'apply', payload, headers)
            assert status == 403, status
            headers['X-CSRF-Token'] = csrf
            bad_origin = {**headers, 'Origin': 'https://untrusted.example'}
            status, _, _ = request(port, 'POST', endpoint + 'apply', payload, bad_origin)
            assert status == 403, status
            import_config={**config, 'points': []}
            automatic={'schemaVersion':1,'configuration':import_config,'channelId':'c1','format':'csv',
                       'contentBase64':base64.b64encode(b'name,typeId,ioa\nSwitch,1,1\nVoltage,13,2\n').decode(),
                       'columns':{},'autoRecognize':True}
            status, _, body=request(port,'POST',endpoint+'point-table/parse',json.dumps(automatic).encode(),headers)
            assert status==200 and len(json.loads(body)['configuration']['points'])==2,(status,body)
            raw=b'name,typeId,ioa\nSwitch,1,1\nVoltage,13,2\n'
            shared_file={'fileId':'shared-file','name':'points.csv','format':'csv','sha256':hashlib.sha256(raw).hexdigest(),
                         'contentBase64':base64.b64encode(raw).decode(),'sheetName':'','headerRow':1,
                         'mapping':{},'defaults':{},'autoRecognize':True,'ioaStart':1}
            shared={'schemaVersion':1,'configuration':import_config,'channelId':'c1','file':shared_file}
            status,_,body=request(port,'POST',endpoint+'point-table/parse',json.dumps(shared).encode(),headers)
            checked=json.loads(body)
            assert status==200 and checked['check']['valid'] and checked['check']['sha256']==shared_file['sha256'],(status,body)
            assert checked['check']['files'][0]['headers'] and len(checked['configuration']['points'])==2,(status,body)
            status,_,_=request(port,'POST',endpoint+'point-table/parse',json.dumps({**shared,'columns':{}}).encode(),headers)
            assert status==400,status
            bad=b'name,typeId\nSwitch,1\nVoltage,invalid\n'
            shared['file']={**shared_file,'contentBase64':base64.b64encode(bad).decode(),'sha256':hashlib.sha256(bad).hexdigest()}
            status,_,body=request(port,'POST',endpoint+'point-table/parse',json.dumps(shared).encode(),headers)
            checked=json.loads(body)
            assert status==422 and not checked['check']['valid'] and any(i['row']==3 for i in checked['check']['issues']),(status,body)
            shared['file']['sha256']='0'*64
            status,_,_=request(port,'POST',endpoint+'point-table/parse',json.dumps(shared).encode(),headers)
            assert status==422,status
            automatic['columns']={'name':0}
            status, _, _=request(port,'POST',endpoint+'point-table/parse',json.dumps(automatic).encode(),headers)
            assert status==422,status
            status, _, body=request(port,'GET',endpoint+'configuration',headers=auth)
            assert status==200 and json.loads(body)['generation']=='0' and not json.loads(body)['configuration']['channels'],(status,body)
            draft_id=str(uuid.uuid4())
            draft_payload=json.dumps({'schemaVersion':1,'draftId':draft_id,'expectedGeneration':'0','configuration':config}).encode()
            status,_,_=request(port,'POST',endpoint+'draft',draft_payload,bad_origin);assert status==403,status
            status,_,_=request(port,'POST',endpoint+'draft',draft_payload,{**headers,'X-CSRF-Token':''});assert status==403,status
            status,_,body=request(port,'POST',endpoint+'draft',draft_payload,headers)
            assert status==200 and json.loads(body)['draft']['state']=='draft',(status,body)
            status,_,body=request(port,'GET',endpoint+'configuration',headers=auth)
            assert status==200 and json.loads(body)['generation']=='0',(status,body)
            status,_,body=request(port,'GET',endpoint+'draft?draftId='+draft_id,headers=auth)
            assert status==200 and json.loads(body)['draft']['publishedGeneration'] is None,(status,body)
            publish_payload=json.dumps({'schemaVersion':1,'draftId':draft_id}).encode()
            status,_,body=request(port,'POST',endpoint+'publish',publish_payload,headers)
            assert status==200 and json.loads(body)['generation']=='1' and json.loads(body)['draft']['state']=='published',(status,body)
            status,_,body=request(port,'POST',endpoint+'publish',publish_payload,headers)
            assert status==200 and json.loads(body)['generation']=='1',(status,body)

            status, _, body = request(port, 'GET', endpoint + 'directory', headers=auth)
            directory=json.loads(body)
            assert status==200 and directory['generation']=='1' and directory['configuration']=={'schemaVersion':1,'channels':config['channels'],'destinations':[],'pointCounts':{'c1':1},'mappingCounts':{}}, (status,body)
            selection_url=endpoint+'selection?'+urlencode({'generation':'1','sha256':directory['sha256']})
            status, _, body=request(port,'GET',selection_url,headers=auth)
            selected=json.loads(body);assert status==200 and selected['configuration']['points']==[] and selected['configuration']['mappings']==[],(status,body)
            status, _, _=request(port,'GET',endpoint+'selection?'+urlencode({'generation':'0','sha256':directory['sha256']}),headers=auth);assert status==409
            status, _, _=request(port,'GET',endpoint+'selection?generation=1',headers=auth);assert status==400
            catalog_query={'generation':'1','sha256':directory['sha256'],'limit':'100','channelId':'c1','kind':'signal'}
            catalog_url=endpoint+'catalog?'+urlencode(catalog_query)
            status, _, _=request(port,'GET',catalog_url)
            assert status==401,status
            status, _, body=request(port,'GET',catalog_url,headers=auth)
            catalog=json.loads(body)['catalog']
            assert status==200 and catalog['count']==1 and catalog['cursors']==[''] and catalog['points'][0]['id']=='p1' and not catalog['points'][0]['channelEnabled'],(status,body)
            status, _, body=request(port,'GET',endpoint+'catalog?'+urlencode({**catalog_query,'order':'source'}),headers=auth)
            assert status==200 and json.loads(body)['catalog']['points'][0]['id']=='p1',(status,body)
            status, _, _=request(port,'GET',endpoint+'catalog?'+urlencode({**catalog_query,'order':'invalid'}),headers=auth)
            assert status==400
            status, _, body=request(port,'GET',endpoint+'catalog?'+urlencode({**catalog_query,'kind':'','pointType':'analog'}),headers=auth)
            assert status==200 and json.loads(body)['catalog']['count']==0,(status,body)
            status, _, _=request(port,'GET',endpoint+'catalog?'+urlencode({**catalog_query,'pointType':'invalid'}),headers=auth);assert status==400
            maintenance={**catalog_query,'pageNumber':'last','searchFields':'nameId','q':'p1'}
            status, _, body=request(port,'GET',endpoint+'catalog?'+urlencode(maintenance),headers=auth)
            page=json.loads(body)['catalog']
            assert status==200 and page['count']==1 and page['pageNumber']==1 and page['afterPointId']=='' and page['points'][0]['id']=='p1',(status,body)
            status, _, _=request(port,'GET',endpoint+'catalog?'+urlencode({**maintenance,'after':'p1'}),headers=auth)
            assert status==400,status
            status, _, _=request(port,'GET',endpoint+'catalog?'+urlencode({**catalog_query,'generation':'0'}),headers=auth)
            assert status==409,status
            status, _, _=request(port,'GET',catalog_url+'&limit=1',headers=auth)
            assert status==400,status
            status, _, _ = request(port, 'GET', endpoint + 'directory')
            assert status==401, status
            status, _, _ = request(port, 'POST', endpoint + 'apply', payload, headers)
            assert status == 409, status
            deadline=time.monotonic()+10
            while True:
                status, _, body = request(port, 'GET', endpoint + 'points?pointId=p1', headers=auth)
                if status==200 or time.monotonic()>deadline: break
                time.sleep(.05)
            assert status == 200 and json.loads(body)['points'][0]['current'] is None, (status, body)
            status, _, body = request(port, 'GET', endpoint + 'channels?channelId=c1', headers=auth)
            assert status == 200 and json.loads(body)['channels'][0]['id'] == 'c1', (status, body)
            status, _, body = request(port, 'GET', endpoint + 'status', headers=auth)
            assert status == 200, (status, body)
            buffers=json.loads(body)['buffers']; assert buffers['soeRetained']=='0' and buffers['soeDropped']=='0'
            status, _, body = request(port, 'GET', endpoint + 'events?epoch='+buffers['soeEpoch']+'&after=0', headers=auth)
            assert status == 200 and json.loads(body)['points']==[], (status, body)
            ws = websocket.create_connection(f'ws://127.0.0.1:{port}{endpoint}realtime?pointId=p1',
                                             origin=ORIGIN, cookie=cookie, timeout=10, http_proxy_host=None)
            snapshot = json.loads(ws.recv())
            assert snapshot['type'] == 'snapshot' and snapshot['points'][0]['current'] is None, snapshot
            status, _, backup = request(port, 'GET', endpoint + 'backup', headers=auth)
            assert status == 200 and backup.startswith(b'PK\x03\x04'), status
            zip_headers = {**auth, 'Origin': ORIGIN, 'X-CSRF-Token': csrf, 'Content-Type': 'application/zip'}
            status, _, _ = request(port, 'POST', endpoint + 'backup/preview', backup[:-1], zip_headers)
            assert status == 422, status
            status, _, body = request(port, 'POST', endpoint + 'backup/preview', backup, zip_headers)
            assert status == 200 and json.loads(body)['configuration']['points'][0]['id'] == 'p1', (status, body)
            probe = socket.socket()
            probe.bind(('127.0.0.1', 0))
            device_port = probe.getsockname()[1]
            probe.close()
            device = subprocess.Popen([str(DEVICE), str(device_port)], stdin=subprocess.PIPE,
                                      stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            wait_for(lambda: owns_listener(device.pid, device_port) or device.poll() is not None)
            assert device.poll() is None and owns_listener(device.pid, device_port)
            config['channels'][0].update(name='changed', enabled=True, port=device_port)
            config['points'][0]['enabled'] = True
            probe = socket.socket()
            probe.bind(('127.0.0.1', 0))
            modbus_port = probe.getsockname()[1]
            probe.close()
            udp = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
            udp.bind(('127.0.0.1',0))
            udp.settimeout(10)
            config['destinations'].append({'id':'udp1', 'name':'UDP', 'enabled':True,
                'protocol':'udpSender', 'address':'127.0.0.1', 'port':udp.getsockname()[1],
                'qualityLossPolicy':'allowWithDiagnostic'})
            config['mappings'].append({'id':'um1', 'pointId':'p1', 'destinationId':'udp1',
                'enabled':True, 'key':'switch-position'})
            config['destinations'].append({'id':'mb1', 'name':'Modbus', 'enabled':True,
                'protocol':'modbusTcpServer', 'address':'127.0.0.1', 'port':modbus_port,
                'qualityLossPolicy':'allowWithDiagnostic'})
            config['mappings'].append({'id':'mm1', 'pointId':'p1', 'destinationId':'mb1',
                'enabled':True, 'address':10, 'table':'discreteInput', 'valueEncoding':'boolean'})
            payload = json.dumps({'schemaVersion': 1, 'expectedGeneration': '1', 'configuration': config}).encode()
            status, _, body = request(port, 'POST', endpoint + 'apply', payload, headers)
            assert status == 200 and json.loads(body)['generation'] == '2', (status, body)
            db = sqlite3.connect(f'file:{data}/forward-config.sqlite?mode=ro',uri=True)
            tables={row[0] for row in db.execute("SELECT name FROM sqlite_master WHERE type='table' AND name NOT LIKE 'sqlite_%'")}
            assert tables=={'metadata','channels','points','destinations','mappings','configuration_drafts','mcp_grant','mcp_audit'}, tables
            before_version=db.execute('PRAGMA data_version').fetchone()[0]
            before_rows=[list(db.execute(f'SELECT * FROM {table} ORDER BY rowid')) for table in sorted(tables)]
            deadline = time.monotonic() + 10
            while time.monotonic() < deadline:
                frame = json.loads(ws.recv())
                if frame.get('type') == 'snapshot' and frame['generation'] == '2':
                    current = frame['points'][0]['current']
                    if current is not None and current['value'] is False:
                        break
                if frame.get('type') == 'changes' and any(p['current'] and p['current']['value'] is False for p in frame['points']):
                    break
            else:
                raise AssertionError('new configuration never produced initial device value')
            wait_for(lambda: owns_listener(forward.pid, modbus_port) or forward.poll() is not None)
            assert forward.poll() is None and owns_listener(forward.pid, modbus_port)
            def modbus_value():
                with socket.create_connection(('127.0.0.1',modbus_port), timeout=2) as client:
                    client.sendall(struct.pack('>HHHBBHH',1,0,6,1,2,10,1))
                    response = b''
                    while len(response) < 10:
                        chunk = client.recv(10 - len(response))
                        if not chunk: raise AssertionError('truncated Modbus response')
                        response += chunk
                    assert response[:9] == struct.pack('>HHHBBB',1,0,4,1,2,1), response
                    return bool(response[9] & 1)
            def udp_value():
                packet, _ = udp.recvfrom(65535)
                assert len(packet) >= 23, packet
                magic, schema, kind, _, _, _, key_size, raw_size, _ = struct.unpack('>4sBBBBHHHq', packet[:22])
                assert magic == b'PCPV' and schema == 1 and kind == 1, packet
                assert len(packet) == 22 + key_size + raw_size + 1, packet
                assert packet[22:22+key_size] == b'switch-position', packet
                assert packet[-1] in (0,1), packet
                return bool(packet[-1])
            assert modbus_value() is False
            assert udp_value() is False
            observed = []
            for value in (1, 0, 1):
                device.stdin.write(f'{value}\n'.encode()); device.stdin.flush()
                deadline = time.monotonic() + 10
                while time.monotonic() < deadline:
                    frame = json.loads(ws.recv())
                    if frame.get('type') == 'changes':
                        observed.extend(p['current']['value'] for p in frame['points'] if p['current'] is not None)
                        if observed and observed[-1] is bool(value):
                            break
                else:
                    raise AssertionError(f'point change {value} not delivered: {observed}')
                wait_for(lambda: modbus_value() is bool(value), timeout=10)
                assert udp_value() is bool(value)
            assert observed == [True, False, True], observed
            assert db.execute('PRAGMA data_version').fetchone()[0]==before_version
            assert [list(db.execute(f'SELECT * FROM {table} ORDER BY rowid')) for table in sorted(tables)]==before_rows
            db.close()
            allowed={'forward-config.sqlite','forward-config.sqlite-wal','forward-config.sqlite-shm','runtime.sock','runtime.sock.lock','codex-mcp.sock'}
            assert {p.name for p in Path(data).iterdir()}<=allowed
            forward.kill(); forward.wait(timeout=5)
            deadline=time.monotonic()+10
            while time.monotonic()<deadline:
                if json.loads(ws.recv()).get('type')=='unavailable': break
            else:
                raise AssertionError('runtime disconnect did not invalidate the subscription')
            forward = subprocess.Popen([str(FORWARD), '--local-runtime-socket', str(sock)],
                                       stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
            deadline=time.monotonic()+15
            while time.monotonic()<deadline:
                frame=json.loads(ws.recv())
                if frame.get('type') in ('snapshot','changes') and any(
                    p['current'] is not None and p['current']['value'] is True for p in frame['points']):
                    break
            else:
                raise AssertionError('runtime restart did not produce a fresh snapshot')
            status, _, body = request(port, 'GET', endpoint + 'diagnostics', headers=auth)
            assert status == 200 and len(json.loads(body)['entries']) <= 1024, (status, body)
            ws.close()
            stop(platform)
            platform = subprocess.Popen([str(PLATFORM), '--forward-local', '--data-dir', data,
                                         '--port', str(port), '--origin', ORIGIN],
                                        stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
            wait_for(lambda: owns_listener(platform.pid, port) or platform.poll() is not None)
            assert platform.poll() is None and owns_listener(platform.pid, port)
            status, _, _ = request(port, 'GET', endpoint + 'configuration', headers=auth)
            assert status == 401, status
            status, response_headers, body = request(port, 'POST', '/api/v1/auth/login', login,
                                                      {'Content-Type': 'application/json', 'Origin': ORIGIN})
            assert status == 200, (status, body)
            cookies = [value.split(';', 1)[0] for name, value in response_headers if name.lower() == 'set-cookie']
            cookie = next(value for value in cookies if value.split('=', 1)[1]); csrf = json.loads(body)['csrfToken']
            auth = {'Cookie': cookie}
            headers = {'Content-Type': 'application/json', 'Origin': ORIGIN, 'Cookie': cookie, 'X-CSRF-Token': csrf}
            zip_headers = {**auth, 'Origin': ORIGIN, 'X-CSRF-Token': csrf, 'Content-Type': 'application/zip'}
            deadline=time.monotonic()+10
            while True:
                status, _, body = request(port, 'GET', endpoint + 'points?pointId=p1', headers=auth)
                if status==200 or time.monotonic()>deadline: break
                time.sleep(.05)
            assert status == 200 and json.loads(body)['points'][0]['current']['value'] is True, (status, body)
            ws = websocket.create_connection(f'ws://127.0.0.1:{port}{endpoint}realtime?pointId=p1',
                                             origin=ORIGIN, cookie=cookie, timeout=10, http_proxy_host=None)
            assert json.loads(ws.recv())['points'][0]['current']['value'] is True
            zip_headers['X-Expected-Generation'] = '2'
            status, _, body = request(port, 'POST', endpoint + 'backup/restore', backup, zip_headers)
            assert status == 200 and json.loads(body)['generation'] == '3', (status, body)
            status, _, body = request(port, 'POST', '/api/v1/auth/logout', b'', headers)
            assert status == 200, (status, body)
            try:
                while ws.recv():
                    pass
            except websocket.WebSocketConnectionClosedException:
                pass
            ws.close()
            status, _, _ = request(port, 'GET', endpoint + 'configuration', headers=auth)
            assert status == 401, status
        finally:
            if udp is not None: udp.close()
            stop(device)
            stop(forward)
            stop(platform)
        files = sorted(p.name for p in Path(data).iterdir())
        assert files == ['forward-config.sqlite'], files
    print('local-forward HTTP integration passed')


if __name__ == '__main__':
    main()
