"""Recovery review on an owned MySQL and actual Scada/Forward processes."""
import hashlib
import http.client
from http.cookies import SimpleCookie
import json
import os
from pathlib import Path
import socket
import subprocess
import secrets
from unittest.mock import patch


def request(port, method, path, body=None, cookie=None, csrf=None):
    headers={'Origin':f'http://127.0.0.1:{port}'}
    if body is not None:headers['Content-Type']='application/json'
    if cookie:headers['Cookie']=cookie
    if csrf:headers['X-CSRF-Token']=csrf
    connection=http.client.HTTPConnection('127.0.0.1',port,timeout=20)
    try:
        connection.request(method,path,body=json.dumps(body) if body is not None else None,headers=headers)
        response=connection.getresponse();data=response.read();status=response.status
        cookies={}
        for name,value in response.getheaders():
            if name.lower()=='set-cookie':
                parsed=SimpleCookie();parsed.load(value)
                for key,morsel in parsed.items():
                    if morsel.value:cookies[key]=morsel.value
        value=json.loads(data) if data else {}
        return status,value,'; '.join(key+'='+secret for key,secret in cookies.items())
    finally:connection.close()


def login(port):
    status,value,cookie=request(port,'POST','/api/v1/auth/login',
        {'schemaVersion':'1','username':'backup-user','password':'BackupFixture-2026!'})
    assert status==200, (status,value)
    assert cookie
    return cookie,value


def failed_restore_trial(record, release, trial, package, provisioner_password, client, old_cookie):
    import runtime
    from instance_generation import directory, resolve
    from instance_restore import preflight, commit_restore, resume_after_interruption
    from instance_storage import GenerationStore
    from instance_tasks import TaskStore
    allowed=lambda:True
    workspace=trial/'failed-restore-work';workspace.mkdir(mode=0o700)
    def digest():
        data=subprocess.check_output(client+['powercommscada','-e',
            'SELECT revision_id,point_id,point_name,row_version FROM logical_points ORDER BY revision_id,point_id;'],timeout=20)
        return hashlib.sha256(data).hexdigest()
    before=digest()
    checked=preflight(record,release,workspace,'failed-restore',package,control=allowed)
    assert checked['phase']=='preflight_complete',checked
    kwargs=dict(provisioner_username='backup_provisioner',provisioner_password='deliberately-wrong-fixture',
                identity_domain='target-test-domain',control=allowed)
    failed=commit_restore(record,release,workspace,'failed-restore',checked['version'],checked['result']['preflightSha256'],**kwargs)
    assert failed['phase']=='failed' and failed['blockers']==['INSTANCE_INSTALL_CONNECT_FAILED'],failed
    state=GenerationStore(directory(record)).read(control=allowed)
    assert state['phase']=='active' and state['active']['id']=='original'
    assert resolve(record)==record and before==digest()
    assert not any(item['processRunning'] for item in runtime.status(record)['components'].values())
    assert commit_restore(record,release,workspace,'failed-restore',checked['version'],checked['result']['preflightSha256'],**kwargs)==failed
    resumed=resume_after_interruption(record,release,workspace,'failed-restore',state['version'],review=False,control=allowed)
    assert resumed['status']=='original_restarted',resumed
    assert all(item['processReady'] for item in runtime.status(record)['components'].values())
    assert resume_after_interruption(record,release,workspace,'failed-restore',state['version'],review=False,control=allowed)==resumed
    assert TaskStore(workspace).read('failed-restore',control=allowed)==failed and before==digest()
    login(runtime.configuration(record,'Scada')['http']['port'])
    return {'failedInstallPreservedOriginal':True,'explicitOriginalRestart':True,'noRepeatedInstallOrStart':True}


def blank_restore_trial(source, release, trial, package, provisioner_password, client, old_cookie):
    import deploy
    import runtime
    from instance_maintenance_trial import free_port
    root=trial/'blank-target';root.mkdir(mode=0o700)
    for name in ('config','data'):(root/name).mkdir(mode=0o700)
    plan={'directories':{'config':str(root/'config'),'data':str(root/'data')},
          'components':['Scada','Forward'],'scenario':'unconfigured','role':'combined'}
    refs,services=deploy.create_configuration(plan)
    record={**source,'scenario':'unconfigured','dataDir':str(root/'data'),'configDir':str(root/'config'),
            'configRefs':refs,'services':services}
    settings=runtime.configuration(record,'Scada')
    schema='blank_target_'+source['scenario']
    subprocess.run(client+['-e',f"CREATE DATABASE `{schema}` CHARACTER SET utf8mb4 COLLATE utf8mb4_0900_as_cs; GRANT ALL ON `{schema}`.* TO 'powercommscada_app'@'127.0.0.1';"],check=True,capture_output=True,timeout=10)
    mysql=runtime.configuration(source,'Scada')['identity']['mysql']
    # Target-fixture setup only: use the schema created by this run's native
    # migration tool, with no source business rows. This is never ZIP content
    # and never part of the product's restore implementation.
    socket_option=next(value for value in client if value.startswith('--socket='))
    ddl=subprocess.check_output(['/usr/bin/mysqldump','--no-defaults',socket_option,'-uroot',
        '--no-data','--no-tablespaces','--set-gtid-purged=OFF','--skip-add-drop-table','powercommscada'],timeout=30)
    subprocess.run(client+[schema],input=ddl,check=True,capture_output=True,timeout=120)
    migration_tables=subprocess.check_output(client+['powercommscada','-e',
        "SELECT TABLE_NAME FROM information_schema.TABLES WHERE TABLE_SCHEMA=DATABASE() AND TABLE_NAME LIKE 'powercommscada_schema_%';"],text=True,timeout=10).splitlines()
    for table in migration_tables:
        assert __import__('re').fullmatch(r'powercommscada_schema_[a-z_]+',table)
        subprocess.run(client+['-e',f'INSERT INTO `{schema}`.`{table}` SELECT * FROM powercommscada.`{table}`;'],check=True,capture_output=True,timeout=10)
    settings['http']['port']=free_port()
    settings['identity']['allowedOrigins']=[f"http://127.0.0.1:{settings['http']['port']}"]
    settings['identity']['bootstrapDefaultAdministrator']=False
    settings['identity']['mysql'].update(port=mysql['port'],databaseName=schema)
    settings['businessSelection']={'directory':str(root/'data/scada/business'),'instanceId':'blank-target-instance'}
    settings['auditJournal']={'directory':str(root/'data/scada/audit'),'instanceId':'blank-target-instance'}
    from business_init import provision_empty
    provision_empty(root/'data/scada/business','blank-target-instance')
    (root/'data/scada/audit').mkdir(mode=0o700)
    settings['forwardIngress']['port']=free_port()
    runtime.atomic_json(Path(refs['scada']),settings)
    forward=runtime.configuration(record,'Forward');forward['scada']['port']=settings['forwardIngress']['port']
    runtime.atomic_json(Path(refs['forward']),forward)
    Path(refs['scadaSecrets']).unlink()
    deploy.write_private(Path(refs['scadaSecrets']),"POWERCOMMSCADA_MYSQL_PASSWORD='"+provisioner_password+
        "'\nPOWERCOMMSCADA_IDENTITY_PEPPER_V1='"+secrets.token_hex(32)+"'\n")
    try:
        report=runtime.start(record,release,timeout=40)
        assert all(item['processReady'] for item in report['components'].values()),report
        result=restore_trial(record,release,root,package,provisioner_password,client,old_cookie)
        result.update(blankTargetWithSeparateSchema=True,targetPepperAndTlsDifferFromSource=True,sourceBusiness=source['scenario'])
        return result
    except BaseException:
        for path in (root/'data/.runtime/scada.log',root/'data/.runtime/forward.log'):
            if path.exists():print('blank-target/'+path.name+': '+path.read_text(errors='replace')[-6000:],flush=True)
        raise
    finally:runtime.stop(record)


def restore_trial(record, release, trial, package, provisioner_password, client, old_cookie):
    import runtime
    from instance_generation import directory, resolve
    from instance_restore import preflight, commit_restore, rollback_restore, resume_after_interruption
    from instance_storage import GenerationStore
    from instance_tasks import TaskStore
    allowed=lambda:True
    workspace=trial/'restore-work';workspace.mkdir(mode=0o700)
    initial=runtime.configuration(record,'Scada');port=initial['http']['port']
    original_database=initial['identity']['mysql']['databaseName']
    def sql(statement):
        return subprocess.check_output(client+[original_database,'-e',statement],text=True,timeout=20).strip()
    preserved_query="SELECT revision_id,point_id,point_name,row_version FROM logical_points ORDER BY revision_id,point_id;"
    old_points=hashlib.sha256(sql(preserved_query).encode()).hexdigest()
    checked=preflight(record,release,workspace,'restore-1',package,control=allowed)
    assert checked['phase']=='preflight_complete',checked
    print(json.dumps({'restoreStage':'preflight_complete'}),flush=True)
    try:
        # Inject an exception after the durable storage switch, before the
        # maintenance fence can be released or any candidate process started.
        # This is a test-only patch, never a production failpoint/environment.
        with patch('instance_restore.StoppedDeployment.release_storage_switch',side_effect=RuntimeError('test interrupted switch')):
            value=commit_restore(record,release,workspace,'restore-1',checked['version'],checked['result']['preflightSha256'],
                provisioner_username='backup_provisioner',provisioner_password=provisioner_password,
                identity_domain='target-test-domain',control=allowed)
        assert value['phase']=='pending_activation',value
        print(json.dumps({'restoreStage':'switched_pending_activation'}),flush=True)
        state=GenerationStore(directory(record)).read(control=allowed)
        assert (Path(record['dataDir'])/'.maintenance/active.json').exists()
        assert not any(item['processRunning'] for item in runtime.status(record)['components'].values())
        resumed=resume_after_interruption(record,release,workspace,'restore-1',state['version'],review=True,control=allowed)
        assert resumed['status']=='review_started',resumed
        assert resume_after_interruption(record,release,workspace,'restore-1',state['version'],review=True,control=allowed)==resumed
        selected=resolve(record);settings=runtime.configuration(selected,'Scada')
        report=runtime.status(record)
        assert report['runtimeMode']=='recovery_review',report
        assert report['components']['Scada']['processReady'],report
        assert not report['components']['Forward']['processRunning'],report
        try:
            with socket.create_connection(('127.0.0.1',initial['forwardIngress']['port']),timeout=.3):
                raise AssertionError('Forward ingress unexpectedly listening')
        except ConnectionRefusedError:pass
        status,_,_=request(port,'GET','/api/v1/recovery/status');assert status==401
        status,_,_=request(port,'GET','/api/v1/auth/me',cookie=old_cookie);assert status==401
        cookie,session=login(port)
        assert session['availableWorkspaces']==[] and session['recovery']['phase']=='pending_activation',session
        status,review,_=request(port,'GET','/api/v1/recovery/status',cookie=cookie)
        assert status==200 and review['dataRestored'] and not review['localBusinessReady'],review
        # Source grants cannot authorize target-maintenance changes. An actual
        # database revocation also invalidates an already issued review session.
        candidate=state['active']['database']['binding']
        sql(f"UPDATE `{candidate}`.iam_users SET enabled=0,authz_version=authz_version+1 WHERE user_id='backup-user';")
        status,_,_=request(port,'GET','/api/v1/recovery/status',cookie=cookie);assert status==401,status
        sql(f"UPDATE `{candidate}`.iam_users SET enabled=1,authz_version=authz_version+1 WHERE user_id='backup-user';")
        cookie,session=login(port)
        for method,path in [('GET','/api/v1/projects'),('POST','/api/v1/publication-tasks'),
                            ('POST','/api/v1/control/commands'),('GET','/api/v1/iam/users'),('POST','/api/v1/web/business')]:
            status,_,_=request(port,method,path,{'schemaVersion':'1'} if method=='POST' else None,cookie,session['csrfToken'])
            assert status==404,(path,status)
        # Exercise the actual SQL account, not merely SHOW GRANTS output.
        secrets=runtime.secrets_environment(Path(selected['configRefs']['scadaSecrets']))
        mysql=settings['identity']['mysql']
        environment={**os.environ,'MYSQL_PWD':secrets[mysql['passwordSecretRef'][4:]]}
        restricted=['/usr/bin/mysql','--no-defaults','--protocol=TCP','-h127.0.0.1',f"-P{mysql['port']}",
                    '-u'+mysql['username'],mysql['databaseName'],'--batch','--skip-column-names']
        similar_schema=candidate.replace('_','x')
        sql(f"CREATE DATABASE `{similar_schema}`; CREATE TABLE `{similar_schema}`.projects(id INT);")
        for statement in ('UPDATE logical_points SET point_name=point_name;',
                          'UPDATE iam_users SET enabled=enabled;',
                          'UPDATE iam_administration_audit SET outcome=outcome;',
                          'CREATE TABLE unauthorized_test(id INT);',f'SELECT COUNT(*) FROM `{original_database}`.projects;',
                          f'SELECT COUNT(*) FROM `{similar_schema}`.projects;'):
            denied=subprocess.run(restricted+['-e',statement],env=environment,capture_output=True,text=True,timeout=10)
            assert denied.returncode!=0 and ('denied' in denied.stderr.lower()),statement
        query=subprocess.check_output(restricted+['-e',"SELECT COUNT(*) FROM iam_sessions WHERE session_id='source-session';"],env=environment,text=True,timeout=10).strip()
        assert query=='0'
        host=directory(record)/state['active']['id']/'host'
        before={str(p.relative_to(host)):hashlib.sha256(p.read_bytes()).hexdigest() for p in host.rglob('*') if p.is_file()}
        runtime.stop(record);restarted=runtime.start(record,release,timeout=40)
        assert restarted['runtimeMode']=='recovery_review' and not restarted['components']['Forward']['processRunning']
        cookie,session=login(port)
        after={str(p.relative_to(host)):hashlib.sha256(p.read_bytes()).hexdigest() for p in host.rglob('*') if p.is_file()}
        assert before==after,'A quarantined host/queue file was changed by review mode'
        again=commit_restore(record,release,workspace,'restore-1',checked['version'],checked['result']['preflightSha256'],
            provisioner_username='backup_provisioner',provisioner_password=provisioner_password,
            identity_domain='target-test-domain',control=allowed)
        assert again==value
        rolled=rollback_restore(record,release,workspace,'restore-1',state['version'],control=allowed)
        assert rolled['status']=='original_restarted',rolled
        assert all(item['processReady'] for item in runtime.status(record)['components'].values())
        assert resolve(record)==record and old_points==hashlib.sha256(sql(preserved_query).encode()).hexdigest()
        assert before=={str(p.relative_to(host)):hashlib.sha256(p.read_bytes()).hexdigest() for p in host.rglob('*') if p.is_file()}
        assert TaskStore(workspace).read('restore-1',control=allowed)['result']['rolledBack']
        return {'originalAccountHttpLogin':True,'sourceSessionRejected':True,'reviewRestartStaysInactive':True,
                'forwardAndBusinessRoutesStopped':True,'sqlBusinessWritesDenied':True,'queueFilesUnchanged':True,
                'preActivationRollbackAndOriginalRestart':True,'interruptedSwitchResumeOnce':True,
                'reviewSessionRevocation':True,'activationTested':False}
    except BaseException:
        for path in (workspace/'task-restore-1.json',workspace/'restore-1/installation.json',
                     Path(record['dataDir'])/'.runtime/scada.log'):
            if path.exists():print(path.name+': '+path.read_text(errors='replace')[-9000:],flush=True)
        raise
