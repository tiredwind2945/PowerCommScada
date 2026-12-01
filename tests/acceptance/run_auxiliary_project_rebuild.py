#!/usr/bin/env python3
"""Exercise project rebuild on a disposable local auxiliary instance and native MySQL."""

import argparse
import base64
import hashlib
import http.client
import json
from pathlib import Path
import shutil
import socket
import subprocess
import sys
import tempfile
import time
from urllib.parse import urlencode

REPO = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPO / 'packaging/product'))
import deploy
import installer
import runtime

PROJECT = 'default-project'
REBUILD = '/api/v1/engineering/project-rebuild'


def available_port():
    with socket.socket() as probe:
        probe.bind(('127.0.0.1', 0))
        return probe.getsockname()[1]


def run(build: Path, evidence: Path, browser: bool):
    evidence.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix='pc-project-rebuild-') as temporary:
        root = Path(temporary)
        port = available_port()
        origin = f'http://127.0.0.1:{port}'
        plan = deploy.instance_plan('auxiliary', root, port)
        prefix, config_dir, data = (Path(plan['directories'][name]) for name in ('prefix', 'config', 'data'))
        config_dir.mkdir(mode=0o700)
        data.mkdir(mode=0o700)
        refs, _ = deploy.create_configuration(plan)
        record = {'schemaVersion': 5, 'scenario': 'auxiliary', 'prefix': str(prefix),
                  'entryPort': port, 'configRefs': refs, 'dataDir': str(data), 'mode': 'user'}
        release = prefix / 'current'
        helpers = release / 'share/powercomm/product'
        helpers.mkdir(parents=True)
        for name in ('managed_mysql.py', 'prepare_mysql.py'):
            shutil.copyfile(REPO / 'packaging/product' / name, helpers / name)
        (release / 'bin').mkdir()
        (release / 'bin/powercommscada-migrate-mysql').symlink_to(
            build / 'server/tools/migrate-mysql/powercommscada-migrate-mysql')
        server = build / 'server/app/powercommscada-server'
        subprocess.run([server, *runtime.instance_arguments(record, initializing=True),
                        '--initialize-instance', '--initialize-only'], check=True, timeout=20)
        installer.prepare_storage(record, release)

        def request(method, path, payload=None, headers=None):
            connection = http.client.HTTPConnection('127.0.0.1', port, timeout=8)
            try:
                connection.request(method, path, json.dumps(payload) if payload is not None else None, headers or {})
                response = connection.getresponse()
                return response.status, response.getheaders(), json.loads(response.read())
            finally:
                connection.close()

        def wait_for(predicate):
            deadline = time.monotonic() + 50
            while time.monotonic() < deadline:
                try:
                    value = predicate()
                    if value:
                        return value
                except (OSError, http.client.HTTPException, json.JSONDecodeError):
                    pass
                time.sleep(0.2)
            raise RuntimeError('The isolated instance did not reach the expected state')

        entry = [server, *runtime.instance_arguments(record)]
        with (evidence / 'instance.log').open('wb') as log:
            process = subprocess.Popen(entry, stdout=log, stderr=subprocess.STDOUT)
            try:
                wait_for(lambda: request('GET', '/api/v1/health')[0] == 200)
                headers = {'Origin': origin, 'Content-Type': 'application/json'}
                status, cookies, session = request('POST', '/api/v1/auth/login',
                    {'schemaVersion': '1', 'username': 'admin', 'password': 'admin123'}, headers)
                assert status == 200, status
                headers['Cookie'] = next(value.split(';',1)[0] for name,value in cookies
                    if name.lower() == 'set-cookie' and value.startswith('PowerCommSCADA-Session=')
                    and not value.startswith('PowerCommSCADA-Session=;'))
                headers['X-CSRF-Token'] = session['csrfToken']

                def get(path):
                    status, _, payload = request('GET', path, headers=headers)
                    assert status == 200, (path, status, payload)
                    return payload

                def initialize(revision):
                    project = get('/api/v1/projects')['projects'][0]
                    return request('POST', '/api/v1/engineering/initialize?' + urlencode({'projectId': PROJECT}), {
                        'schemaVersion': '1', 'projectId': PROJECT, 'revisionId': revision,
                        'operationId': revision + '-initialize', 'expectedProjectRowVersion': project['rowVersion'],
                        'name': 'Rebuild test station', 'scheme': 'auxiliary',
                        'stationInfo': {'name': 'Rebuild test station', 'voltageLevel': '110', 'city': 'Rebuild test city'},
                    }, headers)

                def post(path, fields):
                    status, _, payload = request('POST', path, {
                        'schemaVersion': '1', 'projectId': PROJECT, **fields,
                    }, headers)
                    assert 200 <= status < 300, (path, status, payload)
                    return payload

                options = urlencode({'projectId': PROJECT})

                def publish(revision):
                    status, _, result = initialize(revision)
                    assert status in (200, 201), (status, result)
                    base = '/api/v1/engineering/'
                    revision_query = urlencode({'projectId': PROJECT, 'revisionId': revision})
                    state = get(base + 'setup?' + revision_query)
                    csv = b'sourcePointId,name,type,ioa,typeId,unit\nvoltage,Voltage,analog,2001,13,kV\n'
                    setup = {key:value for key,value in state['setup'].items() if key != 'generatedTemplateVersion'}
                    setup['sources'] = [{
                        'channelId': 'rebuild-test-source', 'name': 'Test source', 'vendor': 'Test',
                        'protocolId': 'iec104', 'nodeId': 'node-1', 'remoteAddress': '127.0.0.1',
                        'port': available_port(), 'commonAddress': 1, 'stationTimeZone': 'UTC',
                        'equipmentCode': 'isolated-input', 'equipmentName': 'Test equipment', 'category': 'general',
                        'stationCode': 'rebuild-station', 'stationName': 'Rebuild test station',
                        'files': [{
                            'fileId': 'old-point-file', 'name': 'points.csv', 'format': 'csv',
                            'contentBase64': base64.b64encode(csv).decode(), 'sha256': hashlib.sha256(csv).hexdigest(),
                            'sheetName': '', 'headerRow': 1, 'mapping': {}, 'defaults': {},
                        }],
                    }]
                    saved = post(base + 'setup?' + options, {
                        'revisionId': revision, 'operationId': revision + '-save',
                        'expectedSetupRowVersion': state['setupRowVersion'], 'expectedRevisionRowVersion': state['revisionRowVersion'],
                        'setup': setup,
                    })
                    versions = {
                        'revisionId': revision,
                        'expectedSetupRowVersion': saved['setupRowVersion'], 'expectedRevisionRowVersion': saved['revisionRowVersion'],
                    }
                    plan = post(base + 'plan?' + options, versions)
                    assert plan['ready'], plan.get('issues')
                    generated = post(base + 'generate?' + options, {
                        **versions, 'operationId': revision + '-generate',
                        **{name:plan[name] for name in ('planSha256','planToken','planCreatedAtUtc')},
                    })
                    version = generated['revisionRowVersion']
                    artifact = post('/api/v1/draft-artifacts', {
                        'revisionId':revision, 'nodeId':'node-1',
                        'expectedRevisionRowVersion':version, 'expectedArtifactRowVersion':'0',
                    })
                    publication = revision + '-activation'
                    post('/api/v1/activation-tasks', {
                        'revisionId':revision, 'nodeId':'node-1', 'publicationId':publication, 'expectedActualRevision':None,
                        'sourceRowVersion':artifact['sourceRowVersion'], 'artifactRowVersion':artifact['artifactRowVersion'],
                    })
                    wait_for(lambda: get('/api/v1/publication-sources?' + revision_query + '&nodeId=node-1').get('nodeOnline'))
                    post('/api/v1/publication-tasks/dispatch', {'publicationId':publication, 'nodeId':'node-1'})
                    def check_publication():
                        task = get('/api/v1/publication-tasks?' + options + '&publicationId=' + publication)
                        assert task['status'] not in ('failed', 'rejected', 'actual_unknown', 'expired'), task['status']
                        return task['status'] == 'completed'
                    wait_for(check_publication)

                revision = 'old-configuration'
                publish(revision)
                project = get('/api/v1/projects')['projects'][0]
                assert project['activeRevisionId'] == revision and project['status'] == 'active', project
                snapshot = data / 'scada/managed-node/managed-snapshot.json'
                assert snapshot.is_file()
                post('/api/v1/draft-revisions', {
                    'revisionId':'old-edit-draft', 'expectedProjectRowVersion':project['rowVersion'],
                    'expectedActiveRevisionId':revision, 'changeNote':'Test draft to be removed',
                })
                project = get('/api/v1/projects')['projects'][0]
                operation = {'schemaVersion': '1', 'projectId': PROJECT, 'operationId': 'project-rebuild-test',
                             'expectedProjectRowVersion': project['rowVersion'],
                             'expectedActiveRevisionId': project['activeRevisionId'], 'confirmation': '重建工程'}
                assert get(REBUILD + '?' + options)['status'] == 'idle'
                assert request('GET', REBUILD + '?' + options)[0] == 401
                assert request('POST', REBUILD, operation, {**headers, 'X-CSRF-Token': 'invalid'})[0] == 403
                assert request('POST', REBUILD, {**operation, 'projectId': 'another-project'}, headers)[0] == 403
                status, _, reply = request('POST', REBUILD, {**operation, 'confirmation': ''}, headers)
                assert status == 400, (status, reply)
                assert get(REBUILD + '?' + options)['status'] == 'idle'
                status, _, reply = request('POST', REBUILD, operation, headers)
                assert status == 202 and reply['status'] == 'accepted', (status, reply)

                def read_receipt():
                    status, _, receipt = request('GET', REBUILD + '?' + options + '&operationId=project-rebuild-test', headers=headers)
                    return receipt if status == 200 and receipt['status'] in ('completed', 'failed') else None

                receipt = wait_for(read_receipt)
                assert receipt['status'] == 'completed', receipt
                current = get('/api/v1/projects')['projects'][0]
                assert current['projectId'] == PROJECT and current['status'] == 'pending_activation'
                assert current['activeRevisionId'] is None
                assert int(current['rowVersion']) == int(project['rowVersion']) + 1
                assert get('/api/v1/draft-revisions/list?' + options)['drafts'] == []
                assert not snapshot.exists()
                publish('new-configuration')
                assert get('/api/v1/projects')['projects'][0]['activeRevisionId'] == 'new-configuration'
                sql = [
                    'mysql', '--defaults-file=' + str(data / 'scada/mysql-control/admin.cnf'),
                    '--socket=' + str(data / 'scada/mysql/mysql.sock'),
                    '--batch', '--skip-column-names', 'powercommscada',
                ]
                audit = subprocess.check_output(sql, input=(
                    "SELECT COUNT(*) FROM iam_administration_audit WHERE action='project.rebuild' "
                    "AND request_id='project-rebuild-test';"), text=True, timeout=10)
                assert audit.strip() == '1', audit
                print('PASS authentication, confirmation, published and draft removal, node snapshot removal, receipt, fresh station initialization and reactivation')
                if browser:
                    subprocess.run(['node', REPO / 'tests/e2e/run_project_rebuild_browser.cjs', origin],
                                   check=True, timeout=140)
            finally:
                process.terminate()
                process.wait(timeout=90)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--build-dir', type=Path, required=True)
    parser.add_argument('--evidence', type=Path, required=True)
    parser.add_argument('--browser', action='store_true')
    args = parser.parse_args()
    run(args.build_dir.resolve(), args.evidence.resolve(), args.browser)
