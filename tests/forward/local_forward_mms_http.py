#!/usr/bin/env python3
"""Standalone MMS → IEC 104 acceptance. Uses temporary config and loopback only."""
import base64
import hashlib
import json
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import uuid
from pathlib import Path

from local_forward_http_integration import ORIGIN, owns_listener, request, stop, wait_for


def free_port():
    with socket.socket() as s:
        s.bind(('127.0.0.1', 0))
        return s.getsockname()[1]


def read_exact(stream, size):
    data = stream.read(size)
    if len(data) != size:
        raise AssertionError('short IEC 104 frame')
    return data


def check_iec104(port):
    with socket.create_connection(('127.0.0.1', port), timeout=8) as peer, peer.makefile('rb') as stream:
        peer.sendall(bytes.fromhex('68 04 07 00 00 00'))  # STARTDT
        assert read_exact(stream, 6) == bytes.fromhex('68 04 0b 00 00 00')
        peer.sendall(bytes.fromhex('68 0e 00 00 00 00 64 01 06 00 01 00 00 00 00 14'))  # General interrogation
        seen = set()
        for _ in range(30):
            start, length = read_exact(stream, 2)
            assert start == 0x68
            frame = read_exact(stream, length)
            if frame[0] & 1:
                continue
            sequence = (int.from_bytes(frame[:2], 'little') + 2).to_bytes(2, 'little')
            peer.sendall(b'\x68\x04\x01\x00' + sequence)
            asdu = frame[4:]
            ti = asdu[0]
            ioa = int.from_bytes(asdu[6:9], 'little')
            if ti == 1 and ioa == 51:
                assert asdu[9] & 0x80 == 0  # Valid, not the unknown startup snapshot.
                seen.add(ti)
            if ti == 13 and ioa == 52:
                assert struct.unpack('<f', asdu[9:13])[0] > 0 and asdu[13] & 0x80 == 0
                seen.add(ti)
            if seen == {1, 13}:
                return
        raise AssertionError(f'IEC 104 receiver missing MMS-derived data: {seen}')


def main(platform, forward, fixture):
    with tempfile.TemporaryDirectory(prefix='forward-mms-http-') as directory:
        data = Path(directory)
        platform_port, output_port = free_port(), free_port()
        scd = Path(__file__).with_name('data') / 'iec61850_minimal.scd'
        processes = []
        with (data / 'process.log').open('wb') as log:
            def spawn(argv, stdout=log):
                p = subprocess.Popen(argv, stdout=stdout, stderr=log)
                processes.append(p)
                return p
            try:
                device = spawn([fixture, '--scd', str(scd), '--interval-ms', '250', '--seconds', '55'], subprocess.PIPE)
                line = device.stdout.readline()
                ready = json.loads(line)
                assert ready['event'] == 'ready', ready
                # Keep simulator stdout draining while it emits updates.
                def drain_output():
                    for _ in device.stdout:
                        pass
                threading.Thread(target=drain_output, daemon=True).start()
                sock = data / 'runtime.sock'
                daemon = spawn([forward, '--local-runtime-socket', str(sock)])
                wait_for(lambda: sock.exists() or daemon.poll() is not None)
                assert daemon.poll() is None
                server = spawn([platform, '--forward-local', '--data-dir', directory,
                                '--port', str(platform_port), '--origin', ORIGIN])
                wait_for(lambda: owns_listener(server.pid, platform_port) or server.poll() is not None)
                assert owns_listener(server.pid, platform_port)
                headers = {'Content-Type': 'application/json', 'Origin': ORIGIN}
                status, cookies, body = request(platform_port, 'POST', '/api/v1/auth/login',
                    json.dumps({'schemaVersion':'1','username':'admin','password':'admin123'}), headers)
                assert status == 200, body
                headers['Cookie'] = next(v.split(';')[0] for k,v in cookies if k.lower()=='set-cookie' and v.split(';')[0].split('=',1)[1])
                headers['X-CSRF-Token'] = json.loads(body)['csrfToken']

                def api(method, path, fields=None, want=200):
                    status, _, body = request(platform_port, method, '/api/forward-local/v1/' + path,
                        json.dumps({'schemaVersion':1, **fields}) if fields is not None else b'', headers)
                    assert status == want, (path, status, body)
                    return json.loads(body)
                xml = scd.read_bytes()
                resource = {'name':scd.name,'bytes':len(xml),'sha256':hashlib.sha256(xml).hexdigest(),
                            'contentBase64':base64.b64encode(xml).decode()}
                directory_query = {'resource':resource,'ied':'','accessPoint':'','report':'','offset':0}
                assert api('POST','iec61850/model',directory_query)['catalog']['total'] == 1
                catalog = api('POST','iec61850/model',dict(directory_query,ied='IED1',accessPoint='S1'))['catalog']
                points = {row['type']:row['key'] for row in catalog['points']}
                mms = {'ied':'IED1','accessPoint':'S1','sha256':resource['sha256'],
                       'reports':[catalog['reports'][0]['key']], 'points':list(points.values())}
                fields = {'resource':resource,'mms':mms,'channelId':'mms-1'}
                selected = api('POST','iec61850/model',fields)['catalog']['points']
                api('POST','iec61850/model',dict(fields,resource=dict(resource,sha256='0'*64)),422)
                assert {p['type'] for p in selected} == {'single_point','analog'}
                config = {'schemaVersion':1,'channels':[{'id':'mms-1','name':'MMS fixture','protocol':'iec61850',
                           'enabled':True,'address':'127.0.0.1','port':ready['port'],'mms':mms,'scl':resource}],
                          'points':selected, 'destinations':[{'id':'out','name':'IEC 104 receiver',
                           'enabled':True,'protocol':'iec104Server','address':'127.0.0.1','port':output_port,'commonAddress':1}],
                          'mappings':[{'id':f'out-{k}','pointId':p['id'],'destinationId':'out','enabled':True,
                            'address':51 if p['type']=='single_point' else 52,'typeId':1 if p['type']=='single_point' else 13}
                            for k,p in enumerate(selected)]}
                draft = str(uuid.uuid4())
                api('POST','draft',{'draftId':draft,'expectedGeneration':'0','configuration':config})
                api('POST','publish',{'draftId':draft})
                current = api('GET','configuration')['configuration']
                assert current['channels'][0]['scl'] == resource
                assert set(p['id'] for p in current['points']) == set(p['id'] for p in selected)
                def has_mms_values():
                    query = '&'.join(f"pointId={p['id']}" for p in selected)
                    status, _, body = request(platform_port,'GET','/api/forward-local/v1/points?'+query,headers=headers)
                    return status==200 and len(json.loads(body)['points'])==2 and all(row.get('current') is not None for row in json.loads(body)['points'])
                wait_for(has_mms_values)
                check_iec104(output_port)
                backup_status, _, backup = request(platform_port, 'GET', '/api/forward-local/v1/backup', headers=headers)
                assert backup_status == 200 and backup.startswith(b'PK')
                status, _, preview = request(platform_port, 'POST', '/api/forward-local/v1/backup/preview', backup,
                    {**headers,'Content-Type':'application/zip'})
                assert status == 200 and json.loads(preview)['configuration'] == current
                stop(daemon)
                daemon = spawn([forward, '--local-runtime-socket', str(sock)])
                wait_for(has_mms_values,timeout=25)
                check_iec104(output_port)
            except Exception:
                log.flush()
                print((data / 'process.log').read_text(errors='replace'), file=sys.stderr)
                raise
            finally:
                for p in reversed(processes):
                    stop(p)
    print('Standalone MMS reporting, config publication and IEC 104 receiver passed')


if __name__ == '__main__':
    main(*sys.argv[1:])
