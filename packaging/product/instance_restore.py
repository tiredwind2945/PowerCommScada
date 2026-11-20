#!/usr/bin/env python3
"""Target-owned ordinary ZIP preflight, isolated installation and review switch.

This CLI never activates restored business or starts restored queue consumers.
It requires local deployment authority independently of any uploaded account.
Frozen scope: Linux user-mode MySQL, same product/schema version; restore stops
at pending_activation. start-review starts identity only, not restored business.
Do not edit storage descriptors or remove retained generations to force startup.
"""
import argparse
from contextlib import contextmanager
import hashlib
import os
from pathlib import Path
import re
import secrets
import shutil
import sys
import tempfile

from instance_backup import (BackupError, CHUNK, Limits, check_control, decode, encode,
                             open_regular, private_directory, run_native, stage_archive, sync_directory)
from instance_generation import (directory as generation_directory, initialize_original,
    prepare_review_binding, read_private, resolve, selected_business, target_binding)
from instance_host import plan_deployment, restore_host
from instance_maintenance import StoppedDeployment, capture_locked_database, process_lease, read_private_json
from instance_storage import GenerationStore
from instance_tasks import TaskStore, atomic, identifier
import runtime


def file_digest(path, control, maximum=Limits().archive):
    digest = hashlib.sha256();size = 0
    with open_regular(path) as (stream, info):
        if info.st_size > maximum:
            raise BackupError('BACKUP_ARCHIVE_SIZE_LIMIT')
        while block := stream.read(CHUNK):
            check_control(control);size += len(block)
            if size > maximum:
                raise BackupError('BACKUP_ARCHIVE_SIZE_LIMIT')
            digest.update(block)
    return digest.hexdigest(), size


def task_workspace(record, directory):
    directory = private_directory(directory)
    for path in (record['dataDir'], record['configDir'], generation_directory(record)):
        path = Path(path)
        if path == directory or path.is_relative_to(directory) or directory.is_relative_to(path):
            raise BackupError('MAINTENANCE_WORKSPACE_NOT_ISOLATED')
    return directory


def native(command, environment, *, control, timeout=3900):
    result = run_native(command, timeout=timeout, environment=environment, control=control)
    if result.returncode:
        code = re.search(rb'(?:^|\n)Package capture failed: ([A-Z][A-Z0-9_]{1,127})\s*$', result.stderr)
        raise BackupError(code[1].decode('ascii') if code else 'RECOVERY_NATIVE_OPERATION_FAILED')
    return decode(result.stdout)


def advance(store, request_id, phase, control, **kwargs):
    current = store.read(request_id, control=control)
    return store.advance(request_id, current['version'], phase, control=control, **kwargs)


def failed(store, request_id, error, control):
    code = str(error) if isinstance(error, BackupError) else 'RECOVERY_OPERATION_FAILED'
    if not re.fullmatch(r'[A-Z][A-Z0-9_]{1,127}', code):
        code = 'RECOVERY_OPERATION_FAILED'
    current = store.read(request_id, control=control)
    # A durable storage switch is still pending activation even if its review
    # listener did not start. Do not disguise the committed switch as no effect.
    if current['phase'] == 'pending_activation':
        return current
    return advance(store, request_id, 'failed', control, blockers=[code])


def confirm_pending_switch(record, store, request_id, *, control):
    """Only a verified durable descriptor can repair a lost task response."""
    task = store.read(request_id, control=control)
    if task['kind'] != 'restore' or task['binding']['deploymentSha256'] != hashlib.sha256(encode(record)).hexdigest():
        raise BackupError('RECOVERY_TASK_INVALID')
    if not (generation_directory(record)/'current.json').exists():
        return None
    state = GenerationStore(generation_directory(record)).read(control=control)
    if state['phase'] != 'pending_activation' or state['operationId'] != request_id:
        return None
    resolve(record)
    result = {'generationId': state['active']['id'], 'storageVersion': state['version'],
              'dataRestored': True, 'activationEligible': False, 'localBusinessReady': False,
              'nodesState': 'not_verified'}
    return store.confirm_restored_pending(request_id, task['version'], result, control=control)


def reconcile_restore(record, workspace, request_id, *, control):
    workspace = task_workspace(record, workspace)
    with process_lease(workspace):
        store = TaskStore(workspace)
        confirmed = confirm_pending_switch(record, store, request_id, control=control)
        if confirmed is not None:return confirmed
        store.recover_interrupted(control=control)
        return store.read(request_id, control=control)


def verify_source(release, manifest, extracted, *, control):
    metadata = manifest['metadata']
    if metadata['coverage'] != 'host_instance' or metadata['database'] != 'mysql':
        raise BackupError('RECOVERY_HOST_MYSQL_PACKAGE_REQUIRED')
    native([str(release/'bin/powercommscada-package-capture'), 'verify-records',
            '--input', str(extracted/'records')], runtime.runtime_environment(release), control=control, timeout=360)
    catalog = decode(read_private(extracted/'records/catalog.json'))
    snapshot = catalog['snapshot']
    if (metadata['sourceSchemaVersion'] != catalog['sourceSchemaVersion']
            or metadata['sourceInstanceId'] != snapshot['sourceDeploymentId']
            or metadata['snapshotTimeUtc'] != snapshot['boundaryUtc']):
        raise BackupError('BACKUP_SOURCE_BINDING_MISMATCH')
    return {**metadata, 'identityDomainId': snapshot['sourceIdentityDomainId']}, catalog


def check_peppers(host, catalog):
    values = decode(read_private(host/'credentials/password-peppers'))
    if (values.get('schemaVersion') != 1 or not isinstance(values.get('values'), dict)
            or 'identity.password.pepper.v1' not in values['values']
            or any(not isinstance(value, str) or not value or any(ord(c)<32 for c in value)
                   for value in values['values'].values())
            or set(catalog['snapshot']['externalSecretRefs']) - set(values['values'])):
        raise BackupError('RECOVERY_ACCOUNT_DEPENDENCY_MISSING')


def preflight(record, release, workspace, request_id, package, *, control, limits=Limits()):
    workspace = task_workspace(record, workspace);identifier(request_id)
    if record['mode'] != 'user' or 'Scada' not in record['components']:
        raise BackupError('RECOVERY_DEPLOYMENT_UNSUPPORTED')
    with process_lease(workspace):
        package_sha, size = file_digest(package, control, limits.archive)
        binding = {'deploymentSha256': hashlib.sha256(encode(record)).hexdigest(),
                   'packageSha256': package_sha, 'targetSha256': target_binding(record)}
        store = TaskStore(workspace)
        task = store.create(request_id, 'restore', binding, control=control)
        if task['phase'] != 'created':
            return task
        def allowed():
            check_control(control)
            return not store.read(request_id, control=control)['cancelRequested']
        try:
            advance(store, request_id, 'preflight', control, progress=5)
            if generation_directory(record).exists():
                raise BackupError('RECOVERY_PREVIOUS_GENERATION_RETAINED')
            target = plan_deployment(record, control=allowed)
            if not target.configuration['Scada'].get('businessSelection', {}).get('instanceId'):
                raise BackupError('RECOVERY_TARGET_INSTANCE_REQUIRED')
            if shutil.disk_usage(workspace).free < size*2+64*1024**2:
                raise BackupError('RECOVERY_SPACE_INSUFFICIENT')
            private = workspace/request_id;private.mkdir(mode=0o700)
            fixed = private/'input.zip'
            with open_regular(package) as (source, _), fixed.open('xb') as output:
                fixed.chmod(0o600);count = 0
                while block := source.read(CHUNK):
                    check_control(allowed);count += len(block)
                    if count > size:
                        raise BackupError('RECOVERY_PACKAGE_CHANGED')
                    output.write(block)
                output.flush();os.fsync(output.fileno())
            if file_digest(fixed, allowed, limits.archive) != (package_sha, size):
                raise BackupError('RECOVERY_PACKAGE_CHANGED')
            sync_directory(private);sync_directory(workspace)
            with stage_archive(fixed, private, limits=limits, control=allowed) as (manifest, extracted):
                metadata, catalog = verify_source(release, manifest, extracted, control=allowed)
                if metadata['producerVersion'] != record['productVersion']:
                    raise BackupError('RECOVERY_PRODUCT_VERSION_INCOMPATIBLE')
                if selected_business(record) not in {'unconfigured', metadata['business']}:
                    raise BackupError('RECOVERY_BUSINESS_MISMATCH')
                total = sum(int(item['size']) for item in manifest['entries'])
                if shutil.disk_usage(generation_directory(record).parent).free < total*3+64*1024**2:
                    raise BackupError('RECOVERY_SPACE_INSUFFICIENT')
                restored = restore_host(extracted, extracted.parent/'host', control=allowed, limits=limits)
                check_peppers(extracted.parent/'host', catalog)
                report = {'schemaVersion': 1, 'metadata': metadata, 'packageSha256': package_sha,
                          'targetSha256': binding['targetSha256'], 'packageBytes': size, 'expandedBytes': total,
                          'participants': [{'id': p['id'], 'recordCount': p['recordCount'], 'sha256': p['sha256']}
                                           for p in catalog['participants']],
                          'hostFileCount': len(restored['files']), 'activationEligible': False,
                          'restoreTarget': 'pending_activation', 'nodesState': 'not_verified'}
                if target_binding(record) != binding['targetSha256']:
                    raise BackupError('RECOVERY_TARGET_CHANGED')
                report_sha = hashlib.sha256(encode(report)).hexdigest()
                atomic(private/'preflight.json', {'report': report, 'sha256': report_sha})
                return advance(store, request_id, 'preflight_complete', control, progress=20,
                               result={'preflightSha256': report_sha, 'report': report})
        except BaseException as error:
            return failed(store, request_id, error, control)


def original_capture(record, release, destination, stopped, *, identity_domain, control, limits):
    plan = plan_deployment(record, control=control)
    settings = plan.configuration['Scada'];mysql = settings['identity']['mysql']
    values = runtime.secrets_environment(Path(record['configRefs']['scadaSecrets']))
    password_ref = mysql['passwordSecretRef']
    if not password_ref.startswith('env:') or not values.get(password_ref[4:]):
        raise BackupError('RECOVERY_TARGET_DATABASE_CREDENTIAL_REQUIRED')
    env = runtime.runtime_environment(release)
    env['POWERCOMM_RECOVERY_SOURCE_PASSWORD'] = values[password_ref[4:]]
    command = [str(release/'bin/powercommscada-package-capture'), 'export-records', '--host-boundary',
               '--output', str(destination/'records'), '--storage-output', str(destination/'mysql-storage'),
               '--host', mysql['host'], '--port', str(mysql['port']), '--database', mysql['databaseName'],
               '--username', mysql['username'], '--password-env', 'POWERCOMM_RECOVERY_SOURCE_PASSWORD',
               '--source-deployment', settings['businessSelection']['instanceId'], '--source-identity-domain', identity_domain]
    if 'connectOptions' in mysql:
        command += ['--connect-options', mysql['connectOptions']]
    capture_locked_database(command, destination, plan, control=control, maintenance=stopped.assert_stopped,
                            environment=env, limits=limits)
    catalog = decode(read_private(destination/'records/catalog.json'))
    if selected_business(record) == 'unconfigured':
        counts = {p['id']: int(p['recordCount']) for p in catalog['participants']}
        if counts.get('project.revisions', 0):
            raise BackupError('RECOVERY_UNCONFIGURED_TARGET_HAS_ENGINEERING')


def commit_restore(record, release, workspace, request_id, expected_version, preflight_sha, *,
                   provisioner_username, provisioner_password, identity_domain, control, limits=Limits()):
    workspace = task_workspace(record, workspace);identifier(request_id)
    if (not isinstance(identity_domain, str) or not re.fullmatch(r'[A-Za-z0-9][A-Za-z0-9_.:-]{0,127}', identity_domain)
            or not isinstance(provisioner_username, str) or not provisioner_username
            or not isinstance(provisioner_password, str) or not provisioner_password):
        raise BackupError('RECOVERY_TARGET_CREDENTIALS_REQUIRED')
    with process_lease(workspace):
        store = TaskStore(workspace);task = store.read(request_id, control=control)
        if (task['kind'] != 'restore'
                or task['binding']['deploymentSha256'] != hashlib.sha256(encode(record)).hexdigest()):
            raise BackupError('RECOVERY_TASK_INVALID')
        if task['phase'] != 'preflight_complete':
            return task # Includes interrupted/failed/unknown: never reinstall.
        if task['version'] != expected_version or task['result']['preflightSha256'] != preflight_sha:
            raise BackupError('RECOVERY_PREFLIGHT_VERSION_CONFLICT')
        private = private_directory(workspace/request_id)
        checked = decode(read_private(private/'preflight.json'))
        if checked['sha256'] != preflight_sha or hashlib.sha256(encode(checked['report'])).hexdigest() != preflight_sha:
            raise BackupError('RECOVERY_PREFLIGHT_CHANGED')
        if (task['binding']['deploymentSha256'] != hashlib.sha256(encode(record)).hexdigest()
                or task['binding']['targetSha256'] != target_binding(record)):
            raise BackupError('RECOVERY_TARGET_CHANGED')
        def allowed():
            check_control(control)
            return not store.read(request_id, control=control)['cancelRequested']
        try:
            if file_digest(private/'input.zip', allowed, limits.archive)[0] != task['binding']['packageSha256']:
                raise BackupError('RECOVERY_PACKAGE_CHANGED')
            with stage_archive(private/'input.zip', private, limits=limits, control=allowed) as (manifest, extracted):
                metadata, catalog = verify_source(release, manifest, extracted, control=allowed)
                advance(store, request_id, 'freezing', control, progress=25)
                with StoppedDeployment(record, request_id, allowed,
                                       expected_target_sha256=task['binding']['targetSha256']) as stopped:
                    if task['binding']['targetSha256'] != target_binding(record):
                        raise BackupError('RECOVERY_TARGET_CHANGED')
                    state = initialize_original(record, identity_domain=identity_domain, control=allowed, maintenance=stopped.assert_stopped)
                    root = generation_directory(record)
                    rollback = root/'rollback-snapshot';rollback.mkdir(mode=0o700)
                    original_capture(record, release, rollback, stopped, identity_domain=identity_domain, control=allowed, limits=limits)
                    generation_id = 'restored-'+secrets.token_hex(16)
                    generation = root/generation_id;generation.mkdir(mode=0o700);sync_directory(root)
                    advance(store, request_id, 'installing', control, progress=40, result={'generationId': generation_id})
                    host_receipt = restore_host(extracted, generation/'host', control=allowed, limits=limits)
                    check_peppers(generation/'host', catalog)
                    review_password = secrets.token_hex(32)
                    atomic(generation/'review-secret.json', {'password': review_password})
                    mysql = runtime.configuration(record, 'Scada')['identity']['mysql']
                    env = runtime.runtime_environment(release)
                    env.update(POWERCOMM_RECOVERY_PROVISIONER_PASSWORD=provisioner_password,
                               POWERCOMM_RECOVERY_REVIEW_PASSWORD=review_password)
                    command = [str(release/'bin/powercommscada-package-capture'), 'install-independent',
                        '--input', str(extracted/'records'), '--storage-input', str(extracted/'files/mysql-storage'),
                        '--host', mysql['host'], '--port', str(mysql['port']), '--database', mysql['databaseName'],
                        '--username', provisioner_username, '--password-env', 'POWERCOMM_RECOVERY_PROVISIONER_PASSWORD',
                        '--installation-receipt', str(private/'installation.json'), '--review-password-env', 'POWERCOMM_RECOVERY_REVIEW_PASSWORD']
                    if 'connectOptions' in mysql:
                        command += ['--connect-options', mysql['connectOptions']]
                    installation = native(command, env, control=allowed)
                    if installation.get('status') != 'candidate_verified' or installation.get('activationEligible') is not False:
                        raise BackupError('RECOVERY_NATIVE_RECEIPT_INVALID')
                    advance(store, request_id, 'verifying', control, progress=80, result={'generationId': generation_id})
                    descriptor = prepare_review_binding(record, generation_id, request_id, generation/'host', metadata,
                                                        installation, review_password, control=allowed)
                    atomic(generation/'verification.json', {'host': host_receipt, 'installation': installation,
                           'preflightSha256': preflight_sha, 'bindingSha256': descriptor['digest']})
                    generations = GenerationStore(root)
                    state = generations.stage(descriptor, state['version'], request_id, control=allowed, maintenance=stopped.assert_stopped)
                    advance(store, request_id, 'switching', control, progress=90, result={'generationId': generation_id})
                    state = generations.switch_verified(state['version'], request_id, descriptor['digest'], control=allowed, maintenance=stopped.assert_stopped)
                    task = advance(store, request_id, 'pending_activation', control, progress=100,
                                   result={'generationId': generation_id, 'storageVersion': state['version'],
                                           'dataRestored': True, 'activationEligible': False, 'localBusinessReady': False,
                                           'nodesState': 'not_verified'})
                    stopped.release_storage_switch(generation_id, 'pending_activation')
                # Only Scada's dedicated review composition can start here.
                runtime.start(record, release)
                return task
        except BaseException as error:
            confirmed = confirm_pending_switch(record, store, request_id, control=control)
            return confirmed if confirmed is not None else failed(store, request_id, error, control)


@contextmanager
def stopped_for_rollback(record, request_id, control, *, only_stopped=False, allow_original_without_storage=False):
    fence_path = Path(record['dataDir'])/'.maintenance/active.json'
    if not fence_path.exists() and not only_stopped:
        with StoppedDeployment(record, request_id, control) as stopped:
            yield stopped.assert_stopped, stopped.release_storage_switch
        return
    # A crashed switch may still own its fence, with the original processes
    # already stopped. Inspect that exact durable task, never reissue a stop.
    with runtime.runtime_lock(record) as state_directory:
        if not fence_path.exists() and only_stopped:
            state = runtime.load_state(state_directory)
            if any(runtime.process_running(p, record['packageId']) for p in state['processes'].values()):
                raise BackupError('RECOVERY_PROCESS_NOT_STOPPED')
            fence_path.parent.mkdir(mode=0o700, exist_ok=True)
            private_directory(fence_path.parent)
            atomic(fence_path, {'schemaVersion': 1, 'requestId': request_id, 'packageId': record['packageId'],
                               'phase': 'stopped', 'processes': state['processes']})
        fence = read_private_json(fence_path)
        if fence['requestId'] != request_id or fence['packageId'] != record['packageId']:
            raise BackupError('RECOVERY_OTHER_MAINTENANCE_ACTIVE')
        def stopped():
            check_control(control)
            state = runtime.load_state(state_directory)
            if state['processes'] != fence['processes'] or any(runtime.process_running(p, record['packageId']) for p in state['processes'].values()):
                raise BackupError('RECOVERY_PROCESS_NOT_STOPPED')
            if read_private_json(fence_path) != fence:
                raise BackupError('RECOVERY_MAINTENANCE_CHANGED')
            return True
        def release(generation_id, phase):
            stopped()
            root = generation_directory(record)
            if allow_original_without_storage and not root.exists() and not root.is_symlink():
                if generation_id != 'original' or phase != 'active':
                    raise BackupError('RECOVERY_SWITCH_NOT_CONFIRMED')
            else:
                value = GenerationStore(root).read(control=control)
                if value['active']['id'] != generation_id or value['phase'] != phase:
                    raise BackupError('RECOVERY_SWITCH_NOT_CONFIRMED')
            resolve(record);fence_path.unlink();sync_directory(fence_path.parent)
        stopped();yield stopped, release


def rollback_restore(record, release, workspace, request_id, expected_storage_version, *, control):
    workspace = task_workspace(record, workspace);identifier(request_id)
    with process_lease(workspace):
        store = TaskStore(workspace);task = store.read(request_id, control=control)
        receipt_path = workspace/request_id/'rollback.json'
        if task['kind'] != 'restore' or task['binding']['deploymentSha256'] != hashlib.sha256(encode(record)).hexdigest():
            raise BackupError('RECOVERY_TASK_INVALID')
        if receipt_path.exists():
            return decode(read_private(receipt_path))
        generations = GenerationStore(generation_directory(record));state = generations.read(control=control)
        if (task['kind'] != 'restore' or task['binding']['deploymentSha256'] != hashlib.sha256(encode(record)).hexdigest()
                or state['operationId'] != request_id or state['phase'] != 'pending_activation'
                or state['version'] != expected_storage_version):
            raise BackupError('RECOVERY_ROLLBACK_VERSION_CONFLICT')
        receipt = {'schemaVersion': 1, 'requestId': request_id, 'status': 'rollback_claimed',
                   'expectedStorageVersion': expected_storage_version, 'activationEligible': False}
        atomic(receipt_path, receipt)
        try:
            with stopped_for_rollback(record, request_id, control) as (stopped, release_switch):
                state = generations.rollback(expected_storage_version, 'rollback-'+request_id, control=control, maintenance=stopped)
                receipt.update(status='storage_rolled_back', storageVersion=state['version']);atomic(receipt_path, receipt)
                release_switch(state['active']['id'], 'active')
            result = runtime.start(record, release)
            receipt.update(status='original_restarted', components=result['components']);atomic(receipt_path, receipt)
            if task['phase'] == 'pending_activation':
                advance(store, request_id, 'rolling_back', control)
                advance(store, request_id, 'completed', control, progress=100, result={'rolledBack': True, 'storageVersion': state['version']})
            return receipt
        except BaseException:
            receipt['status'] = 'rollback_requires_review';atomic(receipt_path, receipt)
            raise


def resume_after_interruption(record, release, workspace, request_id, expected_storage_version, *, review, control):
    """Explicitly start a verified selected generation, never repeat installation."""
    workspace = task_workspace(record, workspace);identifier(request_id)
    with process_lease(workspace):
        task = TaskStore(workspace).read(request_id, control=control)
        if task['kind'] != 'restore' or task['binding']['deploymentSha256'] != hashlib.sha256(encode(record)).hexdigest():
            raise BackupError('RECOVERY_TASK_INVALID')
        name = 'start-review' if review else 'resume-original'
        receipt_path = workspace/request_id/(name+'.json')
        if receipt_path.exists():return decode(read_private(receipt_path))
        root = generation_directory(record)
        no_storage = not root.exists() and not root.is_symlink()
        if no_storage and not review:
            if task['binding'].get('targetSha256') != target_binding(record):
                raise BackupError('RECOVERY_TARGET_CHANGED')
            state = {'version': 0, 'phase': 'active', 'active': {'id': 'original'}}
            generations = None
        else:
            generations = GenerationStore(root);state = generations.read(control=control)
        if (task['kind'] != 'restore' or task['binding']['deploymentSha256'] != hashlib.sha256(encode(record)).hexdigest()
                or state['version'] != expected_storage_version):
            raise BackupError('RECOVERY_RESUME_VERSION_CONFLICT')
        if review:
            if state['phase'] != 'pending_activation' or state['operationId'] != request_id:
                raise BackupError('RECOVERY_PENDING_REVIEW_REQUIRED')
        elif (task['phase'] not in {'failed', 'interrupted'} or state['phase'] not in {'active', 'staged'}
              or state['active']['id'] != 'original'
              or state['phase'] == 'staged' and state['operationId'] != request_id):
            raise BackupError('RECOVERY_ORIGINAL_STORAGE_REQUIRED')
        receipt = {'schemaVersion': 1, 'requestId': request_id, 'status': 'start_claimed',
                   'operation': name, 'expectedStorageVersion': expected_storage_version}
        atomic(receipt_path, receipt)
        try:
            with stopped_for_rollback(record, request_id, control, only_stopped=True,
                                      allow_original_without_storage=no_storage) as (stopped, release_switch):
                if no_storage and task['binding'].get('targetSha256') != target_binding(record):
                    raise BackupError('RECOVERY_TARGET_CHANGED')
                if state['phase'] == 'staged':
                    state = generations.abandon_staged(state['version'], request_id, control=control, maintenance=stopped)
                release_switch(state['active']['id'], state['phase'])
            result = runtime.start(record, release)
            receipt.update(status='review_started' if review else 'original_restarted', components=result['components'])
            atomic(receipt_path, receipt);return receipt
        except BaseException:
            receipt['status'] = 'start_requires_review';atomic(receipt_path, receipt)
            raise


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('operation', choices=['preflight', 'restore', 'query', 'reconcile', 'rollback', 'start-review', 'resume-original'])
    parser.add_argument('--deployment', type=Path, required=True)
    parser.add_argument('--directory', type=Path, required=True)
    parser.add_argument('--request-id', required=True)
    parser.add_argument('--file', type=Path)
    parser.add_argument('--expected-version', type=int)
    parser.add_argument('--preflight-sha256')
    parser.add_argument('--identity-domain')
    parser.add_argument('--provisioner-username')
    parser.add_argument('--provisioner-password-env')
    args = parser.parse_args()
    record, release, _ = runtime.load_deployment(args.deployment)
    control = lambda: private_directory(args.directory) == args.directory
    if args.operation == 'query':
        value = {'task': TaskStore(args.directory).read(args.request_id, control=control)}
        if value['task']['binding']['deploymentSha256'] != hashlib.sha256(encode(record)).hexdigest():
            raise BackupError('RECOVERY_TASK_INVALID')
        if generation_directory(record).exists():
            try:
                value['storage'] = GenerationStore(generation_directory(record)).read(control=control)
            except (BackupError, OSError, KeyError, TypeError):
                # The task remains inspectable even if first initialization
                # crashed before a complete descriptor was published.
                value['storage'] = {'phase': 'reconciliation_required',
                                    'blockers': ['RECOVERY_STORAGE_DESCRIPTOR_UNAVAILABLE']}
        rollback = args.directory/identifier(args.request_id)/'rollback.json'
        if rollback.exists():value['rollback'] = decode(read_private(rollback))
        installation = args.directory/identifier(args.request_id)/'installation.json'
        if installation.exists():value['installation'] = decode(read_private(installation))
        for name in ('start-review', 'resume-original'):
            receipt = args.directory/identifier(args.request_id)/(name+'.json')
            if receipt.exists():value[name] = decode(read_private(receipt))
    elif args.operation == 'reconcile':
        value = reconcile_restore(record, args.directory, args.request_id, control=control)
    elif args.operation == 'preflight':
        if not args.file:parser.error('preflight requires --file')
        value = preflight(record, release, args.directory, args.request_id, args.file, control=control)
    elif args.operation == 'rollback':
        if args.expected_version is None:parser.error('rollback requires --expected-version from storage receipt')
        value = rollback_restore(record, release, args.directory, args.request_id, args.expected_version, control=control)
    elif args.operation in {'start-review', 'resume-original'}:
        if args.expected_version is None:parser.error('resume requires --expected-version from storage receipt')
        value = resume_after_interruption(record, release, args.directory, args.request_id, args.expected_version,
                                          review=args.operation == 'start-review', control=control)
    else:
        if not all((args.expected_version, args.preflight_sha256, args.identity_domain,
                    args.provisioner_username, args.provisioner_password_env)):
            parser.error('restore requires version, preflight digest, target identity domain and provisioner references')
        value = commit_restore(record, release, args.directory, args.request_id, args.expected_version, args.preflight_sha256,
                               provisioner_username=args.provisioner_username, provisioner_password=os.environ[args.provisioner_password_env],
                               identity_domain=args.identity_domain, control=control)
    print(encode(value).decode())
    return 1 if value.get('phase') == 'failed' else 0


if __name__ == '__main__':
    try:raise SystemExit(main())
    except (ValueError, OSError, KeyError, TypeError, RuntimeError):
        print('Recovery operation requires inspection of the original protected receipt', file=sys.stderr)
        raise SystemExit(1)
