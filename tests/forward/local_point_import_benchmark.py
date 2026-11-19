#!/usr/bin/env python3
"""Time isolated local-forward point parsing with repository test fixtures."""
import argparse
import base64
import hashlib
import json
from pathlib import Path
import subprocess
import tempfile
import time

from local_forward_http_integration import owns_listener, wait_for
from local_forward_performance import ORIGIN, available_port, call, stop

ROOT = Path(__file__).resolve().parents[2]
FIXTURES = ROOT / 'tests/fixtures/pointtables'


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--binary', type=Path, required=True, help='local-forward platform executable')
    args = parser.parse_args()
    port = available_port()
    with tempfile.TemporaryDirectory(prefix='local-point-import-benchmark-') as directory:
        process = subprocess.Popen(
            [str(args.binary.resolve()), '--forward-local', '--data-dir', directory,
             '--port', str(port), '--origin', ORIGIN],
            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        try:
            wait_for(lambda: owns_listener(process.pid, port) or process.poll() is not None)
            if not owns_listener(process.pid, port):
                raise RuntimeError('isolated platform did not start')
            status, response_headers, body = call(port, 'POST', '/api/v1/auth/login',
                {'schemaVersion': '1', 'username': 'admin', 'password': 'admin123'},
                {'Origin': ORIGIN, 'Content-Type': 'application/json'})
            if status != 200:
                raise RuntimeError('isolated login failed')
            cookie = next(value.split(';', 1)[0] for name, value in response_headers
                          if name.lower() == 'set-cookie' and value.split(';', 1)[0].split('=', 1)[1])
            headers = {'Cookie': cookie, 'Origin': ORIGIN, 'X-CSRF-Token': json.loads(body)['csrfToken'],
                       'Content-Type': 'application/json'}
            configuration = {'schemaVersion': 1, 'channels': [{'id': 'c1', 'protocol': 'iec104'}],
                             'points': [], 'destinations': [], 'mappings': []}
            csv = ('name,typeId,ioa\n' + ''.join(
                f'Point {i},{1 if i % 2 else 13},{i}\n' for i in range(1, 10001))).encode()
            fixtures = [('xlsx-4', 'xlsx', (FIXTURES / 'automatic-two-sheets.xlsx').read_bytes(), 200, 4),
                        ('xlsx-10000', 'xlsx', (FIXTURES / 'automatic-multisheet-10000.xlsx').read_bytes(), 200, 10000),
                        ('xlsx-10001', 'xlsx', (FIXTURES / 'automatic-multisheet-10001.xlsx').read_bytes(), 422, 0),
                        ('csv-10000', 'csv', csv, 200, 10000)]
            for name, fmt, data, expected_status, expected_points in fixtures:
                request = {'schemaVersion': 1, 'configuration': configuration, 'channelId': 'c1',
                           'format': fmt, 'contentBase64': base64.b64encode(data).decode(), 'columns': {},
                           'autoRecognize': True, 'ioaStart': 1, 'headerRow': 1}
                for repeat in range(3):
                    started = time.monotonic()
                    status, _, body = call(port, 'POST', '/api/forward-local/v1/point-table/parse', request, headers)
                    elapsed = round(time.monotonic() - started, 4)
                    response = json.loads(body)
                    response.pop('requestId', None)
                    points = len(response.get('configuration', {}).get('points', []))
                    if status != expected_status or points != expected_points:
                        raise RuntimeError(f'{name}: unexpected result {status}, {points} points')
                    encoded = json.dumps(response, sort_keys=True, ensure_ascii=False, separators=(',', ':')).encode()
                    print(json.dumps({'case': name, 'run': repeat, 'seconds': elapsed, 'status': status,
                                      'sha256': hashlib.sha256(encoded).hexdigest(),
                                      'code': response.get('code'), 'points': points}), flush=True)
        finally:
            stop(process)


if __name__ == '__main__':
    main()
