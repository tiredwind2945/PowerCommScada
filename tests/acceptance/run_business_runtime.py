#!/usr/bin/env python3
"""Real disposable MySQL + HTTP/TLS coverage for backend business composition."""
import argparse
import hashlib
import http.cookiejar as cookiejar
import json
import os
from pathlib import Path
import secrets
import shutil
import socket
import ssl
import struct
import subprocess
import tempfile
import time
import urllib.error
import urllib.request


def free_port():
    with socket.socket() as sock:
        sock.bind(('127.0.0.1', 0))
        return sock.getsockname()[1]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--build-dir', type=Path, default=Path('.build/linux'))
    parser.add_argument('--evidence', type=Path)
    parser.add_argument('--reselect-only', action='store_true')
    args = parser.parse_args()
    build = args.build_dir.resolve()
    root = Path(tempfile.mkdtemp(prefix='pc-business-runtime-'))
    mysql = server = None
    evidence = {'cases': []}
    try:
        data = root/'mysql'; data.mkdir()
        with (root/'initialize.log').open('wb') as log:
            subprocess.run(['mysqld', '--no-defaults', '--initialize-insecure', f'--datadir={data}'], stdout=log, stderr=log, check=True, timeout=120)
        db_port, http_port, tls_port = free_port(), free_port(), free_port()
        mysql = subprocess.Popen(['mysqld', '--no-defaults', f'--datadir={data}', '--bind-address=127.0.0.1', f'--port={db_port}', '--mysqlx=0', f'--socket={root}/mysql.sock', f'--pid-file={root}/mysql.pid', f'--log-error={root}/mysql.log'], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        client = ['mysql', '--no-defaults', f'--socket={root}/mysql.sock', '-uroot', '--batch', '--skip-column-names']
        for _ in range(150):
            if mysql.poll() is not None: raise RuntimeError('Disposable MySQL failed')
            if subprocess.run(client, input='SELECT 1', text=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL).returncode == 0: break
            time.sleep(.2)
        else: raise RuntimeError('Disposable MySQL startup timed out')
        password = secrets.token_hex(24)
        subprocess.run(client, input=f"CREATE DATABASE powercommscada CHARACTER SET utf8mb4 COLLATE utf8mb4_0900_as_cs; CREATE USER 'powercommscada_app'@'127.0.0.1' IDENTIFIED BY '{password}'; GRANT ALL ON powercommscada.* TO 'powercommscada_app'@'127.0.0.1';", text=True, check=True, stdout=subprocess.DEVNULL)
        env = {**os.environ, 'POWERCOMMSCADA_MYSQL_PASSWORD': password, 'BUSINESS_TRIAL_PASSWORD': 'Business-Runtime-Trial!2026', 'BUSINESS_TRIAL_PEPPER': 'p'*32, 'POWERCOMMSCADA_INSECURE_LAN_HTTP': '1'}
        with (root/'migration.log').open('wb') as log:
            # This database was created empty above and contains no user data.
            subprocess.run([build/'server/tools/migrate-mysql/powercommscada-migrate-mysql', '--port', str(db_port), '--backup-confirmed'], env=env, stdout=log, stderr=log, check=True, timeout=120)
        schema = subprocess.check_output(client+['powercommscada'], input='SELECT MAX(logical_version) FROM powercommscada_schema_migrations;', text=True).strip()
        assert schema=='63', ('Rebuild powercommscada-migrate-mysql before this trial',schema)
        evidence['schemaVersion']=int(schema)
        for name in ('localhost', 'client'):
            subprocess.run(['openssl', 'req', '-x509', '-newkey', 'rsa:2048', '-nodes', '-days', '1', '-keyout', root/f'{name}.key', '-out', root/f'{name}.crt', '-subj', f'/CN={name}', '-addext', 'subjectAltName=DNS:localhost'], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, check=True)
        der = ssl.PEM_cert_to_DER_cert((root/'client.crt').read_text())
        fingerprint = hashlib.sha256(der).hexdigest()
        origin = f'http://127.0.0.1:{http_port}'
        (root/'logs').mkdir(mode=0o700)
        selection = root/'selection'; selection.mkdir(mode=0o700)
        for name, body in [('state.lock', ''), ('state.json', json.dumps({'schemaVersion':1,'instanceId':'business-runtime-trial','business':'','version':'0','operations':[]}))]:
            (selection/name).write_text(body); os.chmod(selection/name, 0o600)
        base = {'schemaVersion':1, 'http':{'listenAddress':'127.0.0.1','port':http_port},
            'auditJournal':{'directory':str(root/'logs'),'instanceId':'business-runtime-trial'},
            'identity':{'enabled':True,'bootstrapDefaultAdministrator':True,'bootstrapInitialPasswordSecretRef':'env:BUSINESS_TRIAL_PASSWORD','allowedOrigins':[origin], 'mysql':{'host':'127.0.0.1','port':db_port,'databaseName':'powercommscada','username':'root','allowEmptyPassword':True},'passwordPepperSecretRefs':{'identity.password.pepper.v1':'env:BUSINESS_TRIAL_PEPPER'}},
            'control':{'enabled':False}, 'forwardIngress':{'enabled':True,'port':tls_port,'listenAddress':'127.0.0.1','serverCertificatePath':str(root/'localhost.crt'),'serverPrivateKeyPath':str(root/'localhost.key'),'caCertificatePath':str(root/'client.crt'),'registrations':[{'certificateSha256':fingerprint,'nodeId':'node-1','machineIdentityId':'machine-1','projectIds':['project-a']}]}}

        def http(path, opener=None, body=None, csrf=None):
            headers={'Accept':'application/json'}
            if body is not None: headers.update({'Content-Type':'application/json','Origin':origin})
            if csrf: headers['X-CSRF-Token']=csrf
            request=urllib.request.Request(origin+path, data=None if body is None else json.dumps(body).encode(), headers=headers)
            try:
                with (opener or urllib.request.build_opener(urllib.request.ProxyHandler({}))).open(request,timeout=10) as reply:
                    return reply.status,json.load(reply)
            except urllib.error.HTTPError as error:
                raw=error.read()
                try: payload=json.loads(raw)
                except ValueError: payload={}
                return error.code,payload

        def wait_ready():
            for _ in range(150):
                if server.poll() is not None: raise RuntimeError('Application exited; '+(root/'server.log').read_text()[-3000:])
                try:
                    code, report=http('/api/v1/health')
                    if code==200: return report
                except OSError: pass
                time.sleep(.2)
            raise RuntimeError('Application startup timed out')

        def capabilities():
            ctx=ssl.create_default_context(cafile=str(root/'localhost.crt'));ctx.minimum_version=ssl.TLSVersion.TLSv1_3
            ctx.load_cert_chain(root/'client.crt',root/'client.key')
            with ctx.wrap_socket(socket.create_connection(('127.0.0.1',tls_port),timeout=5),server_hostname='localhost') as conn:
                hello={'protocolVersion':'1','schemaVersion':1,'messageType':'ForwardHello','nodeId':'node-1','instanceId':'instance-1','machineIdentityId':'machine-1','mode':'managed','appliedConfigRevision':None,
                    'capabilities':['configFirstApply','configReplace','configStateQuery','pointSnapshotCursor','pointUpdateBatch','capabilityNegotiationV1','recoveryObservationTransportV2','alarmRecoveryAnchorV1','recoveryObservationsV1','recoveryObservationsV2','recoveryObservationBoundariesV1','derivedPointInputV1','ev8000PointOutputV1','channelStateV1','forwardingStateV1'],
                    'maxBatchBytes':1048576,'supportedValueKinds':['singlePoint','doublePoint','int64','float64'],'sourceProtocols':['iec104']}
                raw=json.dumps(hello).encode();conn.sendall(struct.pack('>I',len(raw))+raw)
                def read(size):
                    out=b''
                    while len(out)<size:
                        part=conn.recv(size-len(out))
                        if not part: raise RuntimeError('TLS handshake closed')
                        out+=part
                    return out
                size=struct.unpack('>I',read(4))[0];assert size<=65536
                welcome=json.loads(read(size));assert welcome['messageType']=='ForwardWelcome',welcome
                return set(welcome.get('negotiatedCapabilities',[]))

        disabled=['/api/v1/alarms/states','/api/v1/alarms/anchors','/api/v1/alarms/observation-recovery/boundaries','/api/v1/calculations/published','/api/v1/screens/published','/api/v1/equipment/published','/api/v2/equipment/catalog','/api/v1/reports','/api/v1/control/targets']
        excluded={'raw-observation-transport','alarm-anchor-ingress','alarm-pipeline','alarm-event-recovery','calculations','calculation-history','calculated-alarms','derived-outputs','screen-tasks','equipment-tasks','control-tasks','control-feedback','automatic-scenes'}
        forbidden={'alarmRecoveryAnchorV1','recoveryObservationsV1','recoveryObservationsV2','recoveryObservationBoundariesV1','derivedPointInputV1'}
        for business in (('unconfigured',) if args.reselect_only else ('forward','auxiliary','central','unconfigured')):
            config={**base}
            if business=='unconfigured': config['businessSelection']={'directory':str(selection),'instanceId':'business-runtime-trial'}
            else: config['businessPresentation']=business
            (root/'server.json').write_text(json.dumps(config))
            with (root/'server.log').open('ab') as log:
                server=subprocess.Popen([build/'server/app/powercommscada-server','-c',root/'server.json'],env=env,stdout=log,stderr=log)
            report=wait_ready();assert report['business']==business,report
            assert all(c['status']=='ok' for c in report['checks'] if c['name'] in {'module-lifecycle','transport','forward-ingress'}),report
            names={c['name'] for c in report['checks']}
            jar=cookiejar.CookieJar();opener=urllib.request.build_opener(urllib.request.ProxyHandler({}),urllib.request.HTTPCookieProcessor(jar))
            status,login=http('/api/v1/auth/login',opener,{'schemaVersion':'1','username':'admin','password':env['BUSINESS_TRIAL_PASSWORD']});assert status==200,(status,login)
            status,context=http('/api/v1/web/context',opener);assert status==200
            modules=set(context['modules'])
            statuses={path:http(path,opener)[0] for path in disabled}
            case={'business':business,'initialHealthStatus':report['status'],'healthChecks':sorted(names),'modules':sorted(modules),'routes':statuses}
            if business in ('forward','unconfigured'):
                assert not names&excluded,names&excluded
                assert not modules&{'alarms','equipment','screens','control','history'},modules
                assert set(statuses.values())=={404},statuses
            else:
                assert {'alarm-pipeline','calculations','screen-tasks','equipment-tasks','control-tasks'}<=names
                assert {'alarms','equipment','screens','control'}<=modules
                assert all(status!=404 for status in statuses.values()),statuses
            if business!='unconfigured':
                caps=capabilities();case['capabilities']=sorted(caps)
                assert 'ev8000PointOutputV1' in caps,caps
                if business=='forward': assert not caps&forbidden,caps
                else: assert {'alarmRecoveryAnchorV1','recoveryObservationsV1','recoveryObservationsV2'}<=caps,caps
            else:
                assert modules=={'identity'},modules
                assert http('/api/v1/runtime/catalog/projects',opener)[0]==404
                operation='business-first-selection'
                status,setting=http('/api/v1/web/business',opener,{'schemaVersion':'1','business':'forward','expectedVersion':'0','operationId':operation},login['csrfToken'])
                assert status==200 and setting['runtimeReady'] is False,(status,setting)
                initial_pid=server.pid
                for _ in range(120):
                    try:
                        status,setting=http('/api/v1/web/business',opener)
                        if status==200 and setting.get('runtimeReady'): break
                    except OSError: pass
                    time.sleep(.25)
                else: raise RuntimeError('First selection did not activate its backend')
                assert server.pid==initial_pid and server.poll() is None
                assert setting['business']=='forward'
                status,context=http('/api/v1/web/context',opener);assert status==200 and 'points' in context['modules'] and 'alarms' not in context['modules']
                status,original=http('/api/v1/web/business/operation?operationId='+operation,opener);assert status==200 and original['runtimeReady']
                assert len(json.loads((selection/'state.json').read_text())['operations'])==1
                case['firstSelection']={'runtimeReady':True,'originalSessionPreserved':True,'sameProcess':True,'operations':1}
                changes=[]
                for version,target in enumerate(('auxiliary','central','forward'),start=1):
                    op='business-reselect-'+str(version)
                    status,changed=http('/api/v1/web/business/reselect',opener,{'schemaVersion':'1','business':target,'expectedVersion':str(version),'operationId':op},login['csrfToken'])
                    assert status==200 and changed['runtimeReady'] is False,(status,changed)
                    for _ in range(120):
                        try:
                            status,setting=http('/api/v1/web/business',opener)
                            if status==200 and setting.get('runtimeReady'): break
                        except OSError: pass
                        time.sleep(.25)
                    else: raise RuntimeError('Reselected business did not activate')
                    assert setting['business']==target and setting['version']==str(version+1),setting
                    assert server.pid==initial_pid and server.poll() is None
                    status,context=http('/api/v1/web/context',opener);assert status==200,(status,context)
                    assert ('alarms' in context['modules'])==(target!='forward'),context
                    report=wait_ready();assert report['business']==target,report
                    status,receipt=http('/api/v1/web/business/operation?operationId='+op,opener)
                    assert status==200 and receipt['operationVersion']==str(version+1) and receipt['operationBusiness']==target
                    changes.append({'business':target,'version':str(version+1),'runtimeReady':True,'sameProcess':True,'originalSessionPreserved':True})
                case['reselections']=changes
                before=(selection/'state.json').read_bytes()
                # A concurrent project writer must prevent the check/commit
                # window; the production guard times out instead of changing.
                lock_client=subprocess.Popen(client+['powercommscada','--unbuffered'],stdin=subprocess.PIPE,stdout=subprocess.PIPE,stderr=subprocess.PIPE,text=True)
                lock_client.stdin.write("START TRANSACTION; SELECT project_id FROM projects ORDER BY project_id FOR UPDATE; SELECT 'locked'; SELECT SLEEP(5); ROLLBACK;\n")
                lock_client.stdin.close()
                for line in lock_client.stdout:
                    if line.strip()=='locked':break
                status,locked=http('/api/v1/web/business/reselect',opener,{'schemaVersion':'1','business':'auxiliary','expectedVersion':'4','operationId':'while-project-locked'},login['csrfToken'])
                assert status==503,(status,locked)
                lock_client.wait(timeout=10);assert lock_client.returncode==0
                assert (selection/'state.json').read_bytes()==before
                status,projects=http('/api/v1/projects?limit=2',opener);assert status==200
                project=projects['projects'][0]
                status,draft=http('/api/v1/draft-revisions',opener,{'schemaVersion':'1','projectId':project['projectId'],'revisionId':'business-guard-draft','expectedActiveRevisionId':None,'expectedProjectRowVersion':project['rowVersion'],'changeNote':'Disposable business guard trial'},login['csrfToken'])
                assert status in (200,201),(status,draft)
                status,refused=http('/api/v1/web/business/reselect',opener,{'schemaVersion':'1','business':'auxiliary','expectedVersion':'4','operationId':'configured-refused'},login['csrfToken'])
                assert status==409 and refused['code']=='WEB_BUSINESS_CONFIGURED',(status,refused)
                assert (selection/'state.json').read_bytes()==before
                status,session=http('/api/v1/auth/me',opener);assert status==200
                case['configuredRefused']=True;case['concurrentProjectLockRefused']=True;case['selectionBytesPreservedOnRefusal']=True
            evidence['cases'].append(case)
            server.terminate();server.wait(timeout=30);server=None
        evidence['passed']=True
        if args.evidence:
            args.evidence.parent.mkdir(parents=True,exist_ok=True);args.evidence.write_text(json.dumps(evidence,ensure_ascii=False,indent=2)+'\n')
        print(json.dumps({'passed':True,'profiles':len(evidence['cases']),'disabledRoutes':len(disabled),'firstSelection':'same process, original session and one durable operation'}))
    finally:
        if server and server.poll() is None: server.terminate();server.wait(timeout=30)
        if mysql and mysql.poll() is None:
            subprocess.run(['mysqladmin','--no-defaults',f'--socket={root}/mysql.sock','-uroot','shutdown'],stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL,timeout=20)
            mysql.wait(timeout=30)
        if args.evidence and (root/'server.log').exists():
            args.evidence.parent.mkdir(parents=True,exist_ok=True)
            args.evidence.with_suffix('.log').write_bytes((root/'server.log').read_bytes())
        shutil.rmtree(root)


if __name__=='__main__': main()
