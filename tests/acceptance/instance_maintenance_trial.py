"""Real local process/SQL-lock proof, called only with an owned disposable MySQL."""
import json
import hashlib
import os
from pathlib import Path
import select
import shutil
import socket
import subprocess
import time


def free_port():
    with socket.socket() as sock:
        sock.bind(('127.0.0.1', 0))
        return sock.getsockname()[1]


def database_lock_trial(capture, root, port, environment, client):
    command = [str(capture), 'export-records', '--host-boundary', '--port', str(port),
        '--database', 'powercommscada', '--username', 'powercommscada_app',
        '--source-deployment', 'test-instance', '--source-identity-domain', 'test-domain',
        '--output', str(root/'locked-records'), '--storage-output', str(root/'locked-storage')]
    process = subprocess.Popen(command, env=environment, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    try:
        assert select.select([process.stdout], [], [], 15)[0], 'No database lock marker'
        marker = process.stdout.readline()
        assert json.loads(marker)['status'] == 'database_locked'
        blocked = subprocess.run(client+['powercommscada'], input="SET SESSION lock_wait_timeout=1; UPDATE logical_points SET point_name=point_name;", text=True, capture_output=True, timeout=10)
        assert blocked.returncode != 0 and '1205' in blocked.stderr, blocked.stderr
        output, error = process.communicate(b'host-fixed\n', timeout=180)
        assert process.returncode == 0, error.decode()
        assert json.loads(output)['status'] == 'verified'
        subprocess.run(client+['powercommscada'], input='UPDATE logical_points SET point_name=point_name;', text=True, capture_output=True, check=True, timeout=10)
        # Lost coordinator input must abort rather than produce verified records.
        abandoned = command[:]
        abandoned[abandoned.index('--output')+1] = str(root/'abandoned-records')
        abandoned[abandoned.index('--storage-output')+1] = str(root/'abandoned-storage')
        lost = subprocess.run(abandoned, env=environment, input=b'', capture_output=True, timeout=20)
        assert lost.returncode != 0 and b'PACKAGE_HOST_BOUNDARY_FAILED' in lost.stderr
        subprocess.run(client+['powercommscada'], input='UPDATE logical_points SET point_name=point_name;', text=True, capture_output=True, check=True, timeout=10)
        return {'databaseWritersBlocked': True, 'lostPipeReleasesLocks': True}
    finally:
        if process.poll() is None:
            process.kill(); process.wait(timeout=10)
        for stream in (process.stdin, process.stdout, process.stderr):
            if stream: stream.close()


def host_trial(build, capture, root, port, password, pepper, business, restore_client=None, restore_failure=False, blank_target=False):
    import deploy
    import runtime
    from instance_backup import stage_archive, verify_archive
    from instance_host import restore_host
    from instance_maintenance import backup_deployment
    from instance_tasks import TaskStore
    trial = root/('host-'+business); trial.mkdir(mode=0o700)
    for name in ('config', 'data', 'release', 'work'):
        (trial/name).mkdir(mode=0o700)
    release = trial/'release'; (release/'bin').mkdir(mode=0o700)
    # Freeze native executables; the shared build may change concurrently.
    for source, name in [(root/'powercommscada-server', 'server'),
                         (root/'powercomm-forwarderd', 'forward'),
                         (capture, 'powercommscada-package-capture')]:
        shutil.copy2(source, release/'bin'/name)
    for name, executable in [('powercomm-scada-launch', 'server'), ('powercomm-launch', 'forward')]:
        path = release/'bin'/name
        path.write_text('#!/bin/sh\nexec "'+str(release/'bin'/executable)+'" "$@"\n'); path.chmod(0o700)
    plan = {'directories': {'config': str(trial/'config'), 'data': str(trial/'data')},
            'components': ['Scada', 'Forward'], 'scenario': business, 'role': 'combined'}
    refs, services = deploy.create_configuration(plan)
    record = {'schemaVersion': 2, 'mode': 'user', 'scenario': business, 'role': 'combined',
              'components': plan['components'], 'dataDir': str(trial/'data'), 'configDir': str(trial/'config'),
              'configRefs': refs, 'services': services, 'productVersion': '0.1.0', 'packageId': 'isolated-host-trial'}
    scada = runtime.load_json_object(Path(refs['scada']))
    scada['http']['port'] = free_port(); scada['identity']['allowedOrigins'] = [f"http://127.0.0.1:{scada['http']['port']}"]
    scada['identity']['mysql']['port'] = port
    # The runner already installed a real password credential. Do not mix
    # default-administrator bootstrap into a restore acceptance fixture.
    scada['identity']['bootstrapDefaultAdministrator'] = False
    scada['identity']['passwordPepperSecretRefs']['test-pepper'] = 'env:POWERCOMM_TRIAL_PEPPER'
    scada['businessSelection'] = {'directory': str(trial/'data/scada/business'), 'instanceId': 'test-instance'}
    scada['auditJournal'] = {'directory': str(trial/'data/scada/audit'), 'instanceId': 'test-instance'}
    for directory in ('business', 'audit'):
        (trial/'data/scada'/directory).mkdir(mode=0o700)
    scada['forwardIngress']['port'] = free_port()
    scada['forwardIngress']['registrations'][0]['projectIds'] = ['backup-project']
    runtime.atomic_json(Path(refs['scada']), scada)
    forward = runtime.load_json_object(Path(refs['forward']))
    forward['scada']['port'] = scada['forwardIngress']['port']; runtime.atomic_json(Path(refs['forward']), forward)
    Path(refs['scadaSecrets']).unlink()  # Owned, empty fixture created above.
    deploy.write_private(Path(refs['scadaSecrets']),
        "POWERCOMMSCADA_MYSQL_PASSWORD='"+password+"'\nPOWERCOMMSCADA_IDENTITY_PEPPER_V1='"+pepper.decode()+"'\nPOWERCOMM_TRIAL_PEPPER='"+pepper.decode()+"'\n")
    control = lambda: True
    try:
        initial = runtime.start(record, release, timeout=40)
        assert all(item['processReady'] for item in initial['components'].values()), initial
        print(json.dumps({'hostStage':'source_ready','business':business}),flush=True)
        secret_path = Path(refs['scadaSecrets'])
        original_secrets = secret_path.read_bytes()
        secret_path.write_bytes(original_secrets.replace(pepper, b'changed-'+pepper))
        try:
            rejected = backup_deployment(record, release, trial/'work', 'changed-credential', identity_domain='test-domain', control=control)
            assert rejected['phase'] == 'failed' and rejected['blockers'] == ['MAINTENANCE_CAPABILITY_REQUIRED'], rejected
            assert not (trial/'data/.maintenance/active.json').exists()
            assert all(item['processReady'] for item in runtime.status(record)['components'].values())
        finally:
            secret_path.write_bytes(original_secrets)
        old_cookie = None
        if restore_client is not None:
            from instance_restore_trial import login
            old_cookie, _ = login(scada['http']['port'])
        task = backup_deployment(record, release, trial/'work', 'real-host', identity_domain='test-domain', control=control)
        assert task['phase'] == 'completed', task
        print(json.dumps({'hostStage':'backup_verified','business':business}),flush=True)
        assert backup_deployment(record, release, trial/'work', 'real-host', identity_domain='test-domain', control=control) == task
        output = trial/'work'/task['result']['file']
        manifest = verify_archive(output, control=control)
        assert manifest['metadata']['coverage'] == 'host_instance'
        with stage_archive(output, trial/'work', control=control) as (_, extracted):
            restored = restore_host(extracted, trial/'work/restored-host', control=control)
            assert restored['status'] == 'host_files_verified' and not restored['activationEligible']
            credentials = json.loads((trial/'work/restored-host/credentials/password-peppers').read_bytes())
            assert credentials['values']['test-pepper'] == pepper.decode()
            assert (trial/'work/restored-host/forward-state/events.db').exists()
        resumed = runtime.status(record)
        assert all(item['processReady'] for item in resumed['components'].values()), resumed
        boundary = json.loads((trial/'data/.maintenance/boundary-real-host.json').read_bytes())
        assert set(boundary['receipts']) == {'Scada', 'Forward'}
        assert TaskStore(trial/'work').read('real-host', control=control) == task
        review = None
        if restore_client is not None:
            from instance_restore_trial import restore_trial, failed_restore_trial, blank_restore_trial
            review = (blank_restore_trial if blank_target else failed_restore_trial if restore_failure else restore_trial)(
                record, release, trial, output, password, restore_client, old_cookie)
        return {'realProcessesDrained': True, 'originalProcessesResumed': True,
                'stoppedSeconds': boundary['stoppedSeconds'], 'archiveEntries': len(manifest['entries']),
                'hostReadbackVerified': True, 'business': business, 'changedCredentialRejectedBeforeStop': True,
                'reviewRestore': review,
                'nativeSha256': {name: hashlib.sha256((release/'bin'/name).read_bytes()).hexdigest()
                                 for name in ('server','forward','powercommscada-package-capture')}}
    except BaseException:
        # Preserve sanitized task/component diagnostics in this test's log.
        for path in (trial/'work/task-real-host.json', trial/'data/.runtime/scada.log', trial/'data/.runtime/forward.log'):
            if path.exists():
                print(path.name+': '+path.read_text(errors='replace')[-6000:], flush=True)
        raise
    finally:
        runtime.stop(record)
