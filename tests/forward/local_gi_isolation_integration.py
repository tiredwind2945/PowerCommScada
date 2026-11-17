#!/usr/bin/env python3
"""Exercise IEC104 GI timeout isolation against disposable local processes only."""
import json
import socket
import subprocess
import tempfile
import threading
import time

from local_forward_http_integration import DEVICE, FORWARD, ORIGIN, PLATFORM, owns_listener, request, stop, wait_for
from pathlib import Path


def free_port():
    with socket.socket() as probe:
        probe.bind(('127.0.0.1', 0))
        return probe.getsockname()[1]


class StalledInterrogation:
    def __init__(self):
        self.listener = socket.socket()
        self.listener.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.listener.bind(('127.0.0.1', 0))
        self.listener.listen()
        self.port = self.listener.getsockname()[1]
        self.received = threading.Event()
        self.client = None
        self.thread = threading.Thread(target=self.serve, daemon=True)
        self.thread.start()

    def serve(self):
        try:
            client, _ = self.listener.accept()
            self.client = client
            with client:
                client.settimeout(45)
                data = b''
                while True:
                    chunk = client.recv(4096)
                    if not chunk:
                        return
                    data += chunk
                    while len(data) >= 2 and len(data) >= data[1] + 2:
                        frame, data = data[:data[1] + 2], data[data[1] + 2:]
                        if frame[2] == 0x07:
                            client.sendall(bytes.fromhex('68040b000000'))
                        elif frame[2] == 0x43:
                            client.sendall(bytes.fromhex('680483000000'))
                        elif frame[2] & 1 == 0:
                            sequence = ((frame[2] | (frame[3] << 8)) >> 1) + 1
                            ack = (sequence % 32768) << 1
                            client.sendall(bytes([0x68, 4, 1, 0, ack & 255, ack >> 8]))
                            if len(frame) > 6 and frame[6] == 100:
                                self.received.set()
        except (OSError, IndexError):
            pass

    def close(self):
        if self.client:
            try:
                self.client.shutdown(socket.SHUT_RDWR)
            except OSError:
                pass
            self.client.close()
        self.listener.close()
        self.thread.join(timeout=2)


def main():
    platform = forward = healthy = recovered = None
    stalled = StalledInterrogation()
    with tempfile.TemporaryDirectory(prefix='forward-gi-isolation-') as data:
        try:
            port, healthy_port = free_port(), free_port()
            platform = subprocess.Popen([str(PLATFORM), '--forward-local', '--data-dir', data,
                                        '--port', str(port), '--origin', ORIGIN], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            wait_for(lambda: owns_listener(platform.pid, port) or platform.poll() is not None)
            assert platform.poll() is None and owns_listener(platform.pid, port)
            login_headers = {'Content-Type':'application/json', 'Origin':ORIGIN}
            status, response_headers, body = request(port, 'POST', '/api/v1/auth/login',
                json.dumps({'schemaVersion':'1','username':'admin','password':'admin123'}).encode(), login_headers)
            assert status == 200, (status, body)
            cookie = next(v.split(';', 1)[0] for k,v in response_headers if k.lower() == 'set-cookie' and v.split(';',1)[0].split('=',1)[1])
            auth = {'Cookie':cookie}
            headers = {**auth, **login_headers, 'X-CSRF-Token':json.loads(body)['csrfToken']}
            sock = Path(data) / 'runtime.sock'
            forward = subprocess.Popen([str(FORWARD), '--local-runtime-socket', str(sock)], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            wait_for(lambda: sock.exists() or forward.poll() is not None)
            assert forward.poll() is None
            config = {'schemaVersion':1, 'channels':[], 'points':[], 'destinations':[], 'mappings':[]}
            for name, peer_port in [('stalled', stalled.port), ('healthy', healthy_port)]:
                config['channels'].append({'id':name, 'name':name, 'enabled':True, 'protocol':'iec104',
                    'address':'127.0.0.1', 'port':peer_port, 'commonAddress':1, 'timeZone':'UTC',
                    **({'reconnectIntervalMs':1000} if name=='healthy' else {})})
                config['points'].append({'id':'p-'+name, 'channelId':name, 'name':name, 'enabled':True,
                    'type':'single_point', 'address':1, 'typeId':1})
            body = json.dumps({'schemaVersion':1, 'expectedGeneration':'0', 'configuration':config}).encode()
            status, _, result = request(port, 'POST', '/api/forward-local/v1/apply', body, headers)
            assert status == 200, (status, result)
            assert stalled.received.wait(10), 'stalled device did not receive GI'
            healthy = subprocess.Popen([str(DEVICE), str(healthy_port)], stdin=subprocess.PIPE,
                                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            wait_for(lambda: owns_listener(healthy.pid, healthy_port) or healthy.poll() is not None)
            assert healthy.poll() is None
            base = '/api/forward-local/v1/'
            def get(path):
                code, _, response = request(port, 'GET', base + path, headers=auth)
                return json.loads(response) if code == 200 else {'http':code, 'body':response.decode(errors='replace')}
            def current():
                response = get('points?pointId=p-healthy')
                try:
                    return response['points'][0]['current']
                except (KeyError, IndexError):
                    return None
            try:
                wait_for(lambda: current() is not None, timeout=12)
            except AssertionError:
                print('healthy blocked before GI timeout:', get('status'), get('channels?channelId=stalled&channelId=healthy'), flush=True)
                # Keep observing the original implementation to capture the timeout's effect.
                time.sleep(23)
                print('after timeout:', get('status'), get('channels?channelId=stalled&channelId=healthy'), flush=True)
                raise
            assert current()['value'] is False, current()
            print('healthy received its first value while stalled GI was pending', flush=True)
            last_states = None
            deadline = time.monotonic() + 45
            while time.monotonic() < deadline:
                channel_response = get('channels?channelId=stalled&channelId=healthy')
                states = tuple((c['id'], c['state']) for c in channel_response.get('channels', []))
                if states != last_states:
                    print('channel states:', states, flush=True)
                    last_states = states
                if any(name == 'stalled' and state in ('error', 'stopped') for name, state in states):
                    timeout_observed = time.monotonic()
                    break
                time.sleep(.2)
            else:
                raise AssertionError(('no stalled timeout', get('status'), channel_response))
            healthy.stdin.write(b'1\n'); healthy.stdin.flush()
            wait_for(lambda: current() is not None and current()['value'] is True, timeout=10)
            state = get('status')
            channels = get('channels?channelId=stalled&channelId=healthy')
            assert next(c for c in channels['channels'] if c['id']=='healthy')['state']=='running', channels
            print('healthy continued updating after other channel GI timeout:', state, channels, flush=True)
            stalled.close()
            recovered = subprocess.Popen([str(DEVICE), str(stalled.port)], stdin=subprocess.PIPE,
                                         stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            wait_for(lambda: owns_listener(recovered.pid, stalled.port) or recovered.poll() is not None)
            assert recovered.poll() is None and owns_listener(recovered.pid, stalled.port)
            def stalled_current():
                response = get('points?pointId=p-stalled')
                try:
                    return response['points'][0]['current']
                except (KeyError, IndexError):
                    return None
            wait_for(lambda: stalled_current() is not None and stalled_current()['value'] is False, timeout=35)
            delay=time.monotonic()-timeout_observed
            assert delay >= 18.5, f'timed-out channel retried too early: {delay:.2f}s'
            print(f'timed-out channel reconnected and acquired data after {delay:.2f}s', flush=True)
            stop(healthy); healthy = None
            wait_for(lambda: any(c['id']=='healthy' and c['state']!='running' for c in
                                 get('channels?channelId=healthy').get('channels', [])), timeout=10)
            recovered.stdin.write(b'1\n'); recovered.stdin.flush()
            wait_for(lambda: stalled_current() is not None and stalled_current()['value'] is True, timeout=10)
            healthy = subprocess.Popen([str(DEVICE), str(healthy_port)], stdin=subprocess.PIPE,
                                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            wait_for(lambda: owns_listener(healthy.pid, healthy_port) or healthy.poll() is not None)
            assert healthy.poll() is None and owns_listener(healthy.pid, healthy_port)
            wait_for(lambda: current() is not None and current()['value'] is False, timeout=20)
            print('offline channel reconnected after cable/device restoration; other channel stayed live', flush=True)
        finally:
            stop(recovered); stop(healthy); stop(forward); stop(platform); stalled.close()


if __name__ == '__main__':
    main()
