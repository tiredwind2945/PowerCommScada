#!/usr/bin/env python3
"""Independent local maintenance worker for an installed user-mode deployment.

This process and its durable receipts survive business HTTP shutdown. Local OS
ownership is the authority for this CLI; it is not an unauthenticated HTTP API.
Frozen scope: Linux user-mode MySQL, current host and its dedicated database.
Backup interrupts business while fixing the snapshot, then restarts the original
services. A successful backup does not prove restored business can be activated.
"""
from contextlib import contextmanager
import argparse
import fcntl
import hashlib
import os
from pathlib import Path
import secrets
import select
import signal
import stat
import subprocess
import sys
import tempfile
import time

from instance_backup import (BackupError, Source, Limits, _write_archive, check_control,
                             decode, encode, open_regular, private_directory, sync_directory)
from instance_host import plan_deployment, capture_host
from instance_tasks import TaskStore, atomic, identifier
import runtime


def read_private_json(path, maximum=65536):
    with open_regular(path) as (stream, info):
        if info.st_uid != os.geteuid() or info.st_mode & 0o077 or info.st_size > maximum:
            raise BackupError('MAINTENANCE_RECEIPT_INVALID')
        return decode(stream.read(maximum+1))


@contextmanager
def process_lease(directory):
    directory = private_directory(directory)
    fd = os.open(directory/'worker.lock', os.O_CREAT | os.O_RDWR | os.O_NOFOLLOW, 0o600)
    try:
        info = os.fstat(fd)
        if not stat.S_ISREG(info.st_mode) or info.st_uid != os.geteuid() or info.st_mode & 0o077:
            raise BackupError('MAINTENANCE_WORKER_LOCK_INVALID')
        try:
            fcntl.flock(fd, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except BlockingIOError:
            raise BackupError('MAINTENANCE_WORKER_BUSY') from None
        yield
    finally:
        os.close(fd)


class StoppedDeployment:
    """Holds runtime exclusion until the caller fixes all storage snapshots."""
    def __init__(self, record, request_id, control, timeout=150, *, expected_target_sha256=None):
        self.record, self.request_id, self.control = record, identifier(request_id), control
        self.timeout = timeout
        self.directory = Path(record['dataDir'])/'.maintenance'
        self.items = {}
        self.receipts = {}
        self.startup_bindings = {}
        self.lock = None
        self.fixed = False
        self.started = None
        self.expected_target_sha256 = expected_target_sha256

    def __enter__(self):
        if self.record['mode'] != 'user':
            raise BackupError('MAINTENANCE_SYSTEMD_ADAPTER_REQUIRED')
        check_control(self.control)
        self.lock = runtime.runtime_lock(self.record)
        directory = self.lock.__enter__()
        try:
            runtime.assert_maintenance_released(self.record)
            from instance_generation import resolve, target_binding
            self.running_record = resolve(self.record)
            # A different maintenance worker may have switched storage while
            # this caller waited for the runtime lock. Never drain that newer
            # generation using the caller's now-stale preflight.
            if (self.expected_target_sha256 is not None
                    and target_binding(self.record) != self.expected_target_sha256):
                raise BackupError('RECOVERY_TARGET_CHANGED')
            private_directory(self.directory)
            state = runtime.load_state(directory)
            for component in self.running_record['components']:
                item = state['processes'].get(component, {})
                if not runtime.process_running(item, self.record['packageId']) or not item.get('ready'):
                    raise BackupError('MAINTENANCE_RUNNING_INSTANCE_REQUIRED')
                capability = read_private_json(self.directory/component/'capability.json')
                if capability != {'schemaVersion': 1, 'component': component, 'pid': item['pid'],
                                  'startTicks': item['startTicks'], 'protocol': 'drain-v1',
                                  'startupBinding': runtime.maintenance_startup_binding(self.running_record, component)}:
                    raise BackupError('MAINTENANCE_CAPABILITY_REQUIRED')
                self.items[component] = item
                self.startup_bindings[component] = capability['startupBinding']
            self.started = time.monotonic()
            atomic(self.directory/'active.json', {'schemaVersion': 1, 'requestId': self.request_id,
                'packageId': self.record['packageId'], 'phase': 'draining', 'processes': self.items})
            # Stop local acquisition/output before the center drains accepted input.
            for component in ('Forward', 'Scada'):
                if component in self.items:
                    self._drain(component)
            self.assert_stopped()
            atomic(self.directory/'active.json', {'schemaVersion': 1, 'requestId': self.request_id,
                'packageId': self.record['packageId'], 'phase': 'stopped', 'processes': self.items,
                'receipts': self.receipts})
            return self
        except BaseException:
            self.lock.__exit__(*sys.exc_info()); self.lock = None
            # A partial drain is deliberately fenced for original-task review.
            raise

    def _drain(self, component):
        check_control(self.control)
        item = self.items[component]
        request = {'schemaVersion': 1, 'pid': item['pid'], 'startTicks': item['startTicks'],
                   'nonce': secrets.token_hex(32), 'expiresUtc': int(time.time())+min(int(self.timeout), 180)}
        path = self.directory/component
        atomic(path/'request.json', request)
        if not runtime.process_running(item, self.record['packageId']):
            raise BackupError('MAINTENANCE_PROCESS_CHANGED')
        os.kill(item['pid'], signal.SIGUSR1)
        deadline = time.monotonic()+self.timeout
        while runtime.process_running(item, self.record['packageId']):
            check_control(self.control)
            if time.monotonic() >= deadline:
                raise BackupError('MAINTENANCE_DRAIN_TIMEOUT')
            time.sleep(.05)
        receipt = read_private_json(path/'receipt.json')
        if (set(receipt) != {'schemaVersion', 'component', 'pid', 'startTicks', 'nonce', 'drained', 'completedUtc'}
                or receipt['schemaVersion'] != 1 or receipt['component'] != component
                or any(receipt[key] != request[key] for key in ('pid', 'startTicks', 'nonce'))
                or receipt['drained'] is not True or type(receipt['completedUtc']) is not int
                or receipt['completedUtc'] > request['expiresUtc']):
            raise BackupError('MAINTENANCE_DRAIN_NOT_PROVEN')
        self.receipts[component] = receipt

    def assert_stopped(self):
        check_control(self.control)
        if any(runtime.maintenance_startup_binding(self.running_record, component) != binding
               for component, binding in self.startup_bindings.items()):
            raise BackupError('MAINTENANCE_CONFIGURATION_CHANGED')
        # Detect even an uncoordinated runtime state replacement, not just old PIDs.
        state = runtime.load_state(Path(self.record['dataDir'])/'.runtime')
        if state['processes'] != self.items or any(runtime.process_running(item, self.record['packageId']) for item in self.items.values()):
            raise BackupError('MAINTENANCE_WRITER_RESTARTED')
        fence = read_private_json(self.directory/'active.json')
        if fence['requestId'] != self.request_id or fence['packageId'] != self.record['packageId']:
            raise BackupError('MAINTENANCE_FENCE_CHANGED')
        return True

    def release_for_original_restart(self):
        self.assert_stopped()
        # Only called for backup: neither data binding nor execution state changed.
        atomic(self.directory/('boundary-'+self.request_id+'.json'), {
            'schemaVersion': 1, 'requestId': self.request_id, 'receipts': self.receipts,
            'stoppedSeconds': round(time.monotonic()-self.started, 3), 'phase': 'snapshot_fixed'})
        (self.directory/'active.json').unlink()
        sync_directory(self.directory)
        self.fixed = True

    def release_storage_switch(self, generation_id, phase):
        """Release only the exact persisted switch while every writer is stopped."""
        from instance_generation import directory, resolve
        from instance_storage import GenerationStore
        self.assert_stopped()
        value = GenerationStore(directory(self.record)).read(control=self.control)
        if value['active']['id'] != generation_id or value['phase'] != phase or phase not in {'pending_activation', 'active'}:
            raise BackupError('RECOVERY_SWITCH_NOT_CONFIRMED')
        resolve(self.record)  # Full binding and configuration verification.
        check_control(self.control)
        (self.directory/'active.json').unlink();sync_directory(self.directory)
        self.fixed = True

    def __exit__(self, *args):
        if self.lock:
            self.lock.__exit__(*args)
            self.lock = None


def resume_original_backup(record, release, directory, request_id, expected_version, *, control):
    """Explicit recovery of the original backup task, never a restore rollback.

    A drain failure does not mean a successful backup. The unchanged source can
    be restarted only after all recorded processes have actually exited. Persist
    restart intent first; a lost restart response is queried, never repeated.
    """
    directory = private_directory(directory)
    identifier(request_id)
    with process_lease(directory):
        store = TaskStore(directory)
        task = store.read(request_id, control=control)
        receipt_path = directory/('resume-'+request_id+'.json')
        if receipt_path.exists():
            return read_private_json(receipt_path)
        if (task['kind'] != 'backup' or task['version'] != expected_version
                or task['phase'] not in {'failed', 'interrupted'}
                or task['binding']['deploymentSha256'] != hashlib.sha256(encode(record)).hexdigest()):
            raise BackupError('MAINTENANCE_ORIGINAL_TASK_REVIEW_REQUIRED')
        with runtime.runtime_lock(record) as state_directory:
            fence_path = Path(record['dataDir'])/'.maintenance/active.json'
            fence = read_private_json(fence_path)
            state = runtime.load_state(state_directory)
            if (fence['requestId'] != request_id or fence['packageId'] != record['packageId']
                    or fence['phase'] not in {'draining', 'stopped'}
                    or state['processes'] != fence['processes']
                    or any(runtime.process_running(item, record['packageId']) for item in state['processes'].values())):
                raise BackupError('MAINTENANCE_ORIGINAL_PROCESS_NOT_STOPPED')
            check_control(control)
            receipt = {'schemaVersion': 1, 'requestId': request_id, 'taskVersion': expected_version,
                       'status': 'restart_claimed', 'backupSucceeded': False}
            atomic(receipt_path, receipt)
            fence_path.unlink(); sync_directory(fence_path.parent)
        try:
            check_control(control)
            status = runtime.start(record, release)
            receipt.update(status='original_restarted', components=status['components'])
            atomic(receipt_path, receipt)
            return receipt
        except BaseException:
            receipt['status'] = 'restart_unknown'
            atomic(receipt_path, receipt)
            raise


def capture_locked_database(command, root, host_plan, *, control, maintenance, environment, limits=Limits()):
    """Native table locks span SQLite/files/credentials and database capture."""
    with tempfile.TemporaryFile() as errors:
        process = subprocess.Popen(command, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=errors, env=environment)
        try:
            deadline = time.monotonic()+360
            marker = b''
            while b'\n' not in marker:
                check_control(control); check_control(maintenance)
                if time.monotonic() >= deadline or process.poll() is not None:
                    raise BackupError('MAINTENANCE_DATABASE_LOCK_FAILED')
                if select.select([process.stdout], [], [], .1)[0]:
                    marker += os.read(process.stdout.fileno(), 4096)
                    if len(marker) > 4096:
                        raise BackupError('MAINTENANCE_DATABASE_PROTOCOL_INVALID')
            if decode(marker.strip()) != {'schemaVersion': 1, 'status': 'database_locked'}:
                raise BackupError('MAINTENANCE_DATABASE_PROTOCOL_INVALID')
            def held():
                check_control(control); check_control(maintenance)
                return process.poll() is None
            host_catalog, host_sources = capture_host(host_plan, root/'host', control=control, maintenance=held, limits=limits)
            check_control(held)
            process.stdin.write(b'host-fixed\n'); process.stdin.flush()
            process.stdin.close(); process.stdin = None
            while True:
                check_control(control); check_control(maintenance)
                if time.monotonic() >= deadline:
                    raise BackupError('MAINTENANCE_DATABASE_CAPTURE_TIMEOUT')
                try:
                    output, _ = process.communicate(timeout=.2)
                    break
                except subprocess.TimeoutExpired:
                    continue
            if process.returncode != 0 or len(output) > 4096 or decode(output).get('status') != 'verified':
                raise BackupError('MAINTENANCE_DATABASE_CAPTURE_FAILED')
            return host_catalog, host_sources
        finally:
            if process.poll() is None:
                process.terminate()
                try:
                    process.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    process.kill(); process.wait(timeout=5)
            if process.stdin:
                process.stdin.close()
            if process.stdout:
                process.stdout.close()


def backup_deployment(record, release, directory, request_id, *, identity_domain, control, limits=Limits()):
    """Complete stopped user-mode MySQL host capture; no restore/activation here."""
    directory = private_directory(directory)
    for source in (Path(record['dataDir']), Path(record['configDir'])):
        if directory == source or directory.is_relative_to(source) or source.is_relative_to(directory):
            raise BackupError('MAINTENANCE_WORKSPACE_NOT_ISOLATED')
    identifier(request_id); identifier(identity_domain)
    tasks = TaskStore(directory)
    with process_lease(directory):
        check_control(control)
        task = tasks.create(request_id, 'backup', {'packageId': record['packageId'], 'identityDomain': identity_domain,
                                                  'deploymentSha256': hashlib.sha256(encode(record)).hexdigest()}, control=control)
        # Retry/refresh queries the original receipt; it never repeats an effect.
        if task['phase'] != 'created':
            return task
        def allowed():
            check_control(control)
            return not tasks.read(request_id, control=control)['cancelRequested']
        def phase(name, progress, result=None, blockers=()):
            current = tasks.read(request_id, control=control)
            return tasks.advance(request_id, current['version'], name, progress=progress,
                                 result=result, blockers=blockers, control=control)
        try:
            from instance_generation import resolve
            if resolve(record) != record:
                raise BackupError('MAINTENANCE_REVIEW_INSTANCE_NOT_BACKUP_SOURCE')
            plan = plan_deployment(record, control=allowed)
            settings = plan.configuration.get('Scada', {})
            instance = settings.get('businessSelection', {}).get('instanceId')
            if not instance or not settings.get('identity', {}).get('enabled'):
                raise BackupError('MAINTENANCE_MYSQL_INSTANCE_ID_REQUIRED')
            business = settings.get('businessPresentation')
            if not business:
                selection = read_private_json(plan.roots['business-selection']/'state.json', 1024**2)
                business = selection.get('business')
            if business not in {'forward', 'auxiliary', 'central'}:
                raise BackupError('MAINTENANCE_SELECTED_BUSINESS_REQUIRED')
            mysql = settings['identity']['mysql']
            env = runtime.runtime_environment(release)
            values = runtime.secrets_environment(Path(record['configRefs']['scadaSecrets']))
            ref = mysql.get('passwordSecretRef', '')
            if not ref.startswith('env:') or ref[4:] not in values:
                raise BackupError('MAINTENANCE_DATABASE_CREDENTIAL_REQUIRED')
            env['POWERCOMM_BACKUP_DATABASE_PASSWORD'] = values[ref[4:]]
            phase('freezing', 5)
            with tempfile.TemporaryDirectory(prefix='.fixed-', dir=directory) as temp:
                root = Path(temp)
                command = [str(release/'bin/powercommscada-package-capture'), 'export-records', '--host-boundary',
                           '--output', str(root/'records'), '--storage-output', str(root/'mysql-storage'),
                           '--host', mysql['host'], '--port', str(mysql['port']), '--database', mysql['databaseName'],
                           '--username', mysql['username'], '--password-env', 'POWERCOMM_BACKUP_DATABASE_PASSWORD',
                           '--source-deployment', instance, '--source-identity-domain', identity_domain]
                if 'connectOptions' in mysql:
                    command += ['--connect-options', mysql['connectOptions']]
                with StoppedDeployment(record, request_id, allowed) as stopped:
                    # Re-read current portable credentials/configuration after writers stop.
                    fixed_plan = plan_deployment(record, control=allowed)
                    if fixed_plan.configuration != plan.configuration or fixed_plan.credentials != plan.credentials:
                        raise BackupError('MAINTENANCE_CONFIGURATION_CHANGED')
                    host, host_sources = capture_locked_database(command, root, fixed_plan,
                        control=allowed, maintenance=stopped.assert_stopped, environment=env, limits=limits)
                    catalog = decode((root/'records/catalog.json').read_bytes())
                    pepper_refs = set(settings['identity'].get('passwordPepperSecretRefs', {}))
                    if set(catalog['snapshot']['externalSecretRefs']) - pepper_refs:
                        raise BackupError('HOST_SECRET_PARTICIPANT_MISSING')
                    phase('snapshot_fixed', 60)
                    stopped.release_for_original_restart()
                runtime.start(record, release)
                metadata = {'business': business, 'database': 'mysql', 'sourceSchemaVersion': catalog['sourceSchemaVersion'],
                            'producerVersion': record['productVersion'], 'sourceInstanceId': instance,
                            'snapshotTimeUtc': catalog['snapshot']['boundaryUtc'], 'coverage': 'host_instance'}
                restore_info = root/'restore-info.json'
                atomic(restore_info, {'schemaVersion': 1, 'coverage': 'host_instance',
                    'sourceDeployment': host['deployment'], 'sourceConfiguration': host['sourceConfiguration'],
                    'maintenance': read_private_json(Path(record['dataDir'])/'.maintenance'/('boundary-'+request_id+'.json')),
                    'targetRequirements': {'database': 'mysql', 'schemaVersion': catalog['sourceSchemaVersion']},
                    'activationEligible': False, 'remoteNodeLocalStateIncluded': False,
                    'blockers': ['INDEPENDENT_INSTALLATION_REQUIRED', 'NODE_REVIEW_AND_EXPLICIT_ACTIVATION_REQUIRED']})
                sources = [Source(restore_info, 'restore-info.json', 'metadata'),
                           Source(root/'records/catalog.json', 'records/catalog.json', 'metadata'), *host_sources]
                for participant in catalog['participants']:
                    for name in participant['segments']:
                        sources.append(Source(root/'records'/name, 'records/'+name, 'records'))
                for path in sorted((root/'mysql-storage').iterdir()):
                    sources.append(Source(path, 'files/mysql-storage/'+path.name, 'resource'))
                phase('compressing', 70)
                output = directory/('backup-'+request_id+'.zip')
                manifest = _write_archive(output, metadata, sources, limits=limits, control=allowed)
                phase('verifying', 95)
                # _write_archive already independently reread every published byte.
                return phase('completed', 100, {'file': output.name, 'coverage': 'host_instance',
                    'entryCount': len(manifest['entries']), 'activationEligible': False})
        except BaseException as error:
            code = str(error) if isinstance(error, BackupError) else 'MAINTENANCE_OPERATION_FAILED'
            if not __import__('re').fullmatch(r'[A-Z][A-Z0-9_]{1,127}', code):
                code = 'MAINTENANCE_OPERATION_FAILED'
            try:
                return phase('failed', 0, blockers=[code])
            except BackupError:
                # An authority failure cannot be bypassed to write a success/failure receipt.
                raise error


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('operation', choices=['backup', 'query', 'cancel', 'reconcile', 'resume-original'])
    parser.add_argument('--deployment', type=Path)
    parser.add_argument('--directory', type=Path, required=True)
    parser.add_argument('--request-id', required=True)
    parser.add_argument('--identity-domain')
    parser.add_argument('--expected-version', type=int)
    args = parser.parse_args()
    directory = private_directory(args.directory)
    # OS file ownership is the explicit local maintenance authority. Remote
    # adapters must supply their own current, revocable authorization callbacks.
    control = lambda: private_directory(directory) == directory
    store = TaskStore(directory)
    if args.operation == 'query':
        value = store.read(args.request_id, control=control)
    elif args.operation == 'cancel':
        value = store.cancel(args.request_id, args.expected_version, control=control)
    elif args.operation == 'reconcile':
        with process_lease(directory):
            value = store.recover_interrupted(control=control)
    elif args.operation == 'resume-original':
        if not args.deployment or args.expected_version is None:
            parser.error('resume-original requires --deployment and --expected-version')
        record, release, _ = runtime.load_deployment(args.deployment)
        value = resume_original_backup(record, release, directory, args.request_id, args.expected_version, control=control)
    else:
        if not args.deployment or not args.identity_domain:
            parser.error('backup requires --deployment and --identity-domain')
        record, release, _ = runtime.load_deployment(args.deployment)
        value = backup_deployment(record, release, directory, args.request_id,
                                  identity_domain=args.identity_domain, control=control)
    print(encode(value).decode())
    return 1 if isinstance(value, dict) and value.get('phase') == 'failed' else 0


if __name__ == '__main__':
    try:
        raise SystemExit(main())
    except (ValueError, OSError, KeyError, TypeError, subprocess.SubprocessError):
        print('Maintenance operation failed; inspect the original protected task receipt', file=sys.stderr)
        raise SystemExit(1)
