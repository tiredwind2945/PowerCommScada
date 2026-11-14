#!/usr/bin/env python3
"""Bounded Linux audit sweeps. Only the native retention tool interprets/cleans rows.
Private local deployment configuration; no scheduler or grants are installed here.
"""
import argparse
import datetime
import hashlib
import json
import os
import pathlib
import re
import selectors
import stat
import subprocess
import sys
import time
import uuid

import audit_archive
import audit_spool

MAX_ARCHIVE = 16 * 1024 * 1024
METADATA_RESERVE = 65536
HEX = re.compile(r'[a-f0-9]{64}')
ARCHIVE_NAME = re.compile(r'batch-[a-f0-9-]{36}\.json')
SCHEMA = pathlib.Path(__file__).resolve().parent / 'audit-maintenance.schema.json'
if not SCHEMA.is_file():
    SCHEMA = pathlib.Path(__file__).resolve().parents[2] / 'contracts/audit/v1/maintenance.schema.json'


class MaintenanceError(Exception):
    pass


class BudgetReached(Exception):
    pass


def canonical(value):
    return audit_archive.canonical(value)


def sha(data):
    return hashlib.sha256(data).hexdigest()


def absolute(value):
    path = pathlib.Path(value)
    if not path.is_absolute() or '..' in path.parts or str(path) != value:
        raise MaintenanceError('PATH_INVALID')
    return path


def read_at(directory, name, maximum=32768):
    fd = os.open(name, os.O_RDONLY | os.O_NOFOLLOW | os.O_NONBLOCK, dir_fd=directory)
    with os.fdopen(fd, 'rb') as stream:
        info = os.fstat(stream.fileno())
        if (not stat.S_ISREG(info.st_mode) or info.st_uid != os.geteuid()
                or stat.S_IMODE(info.st_mode) != 0o600 or info.st_nlink != 1 or info.st_size > maximum):
            raise MaintenanceError('PRIVATE_FILE_INVALID')
        data = stream.read(maximum + 1)
        if len(data) > maximum:
            raise MaintenanceError('FILE_TOO_LARGE')
        return data


def read_private(path, maximum=32768):
    path = absolute(path)
    directory = audit_spool.open_directory(path.parent)
    try:
        return read_at(directory, path.name, maximum)
    finally:
        os.close(directory)


def write_at(directory, name, value, replace=False):
    data = canonical(value)
    if len(data) > 32768:
        raise MaintenanceError('METADATA_TOO_LARGE')
    if replace:
        try:
            read_at(directory, name)
        except FileNotFoundError:
            pass
    temporary = '.state-' + str(uuid.uuid4()) + '.tmp' if replace else name
    fd = os.open(temporary, os.O_WRONLY | os.O_CREAT | os.O_EXCL | os.O_NOFOLLOW, 0o600, dir_fd=directory)
    with os.fdopen(fd, 'wb') as stream:
        stream.write(data)
        stream.flush()
        os.fsync(stream.fileno())
    if replace:
        os.replace(temporary, name, src_dir_fd=directory, dst_dir_fd=directory)
    os.fsync(directory)


def check_executable(value):
    path = absolute(value)
    # Installed binaries may be readable/executable by others, never writable.
    for parent in reversed(path.parents):
        info = parent.lstat()
        if (not stat.S_ISDIR(info.st_mode) or info.st_uid not in (0, os.geteuid())
                or (info.st_mode & 0o022 and not (info.st_uid == 0 and info.st_mode & stat.S_ISVTX))):
            raise MaintenanceError('EXECUTABLE_PATH_INVALID')
    info = path.lstat()
    if (not stat.S_ISREG(info.st_mode) or info.st_uid not in (0, os.geteuid())
            or info.st_mode & 0o022 or info.st_nlink != 1 or not os.access(path, os.X_OK)):
        raise MaintenanceError('EXECUTABLE_INVALID')


def config_from(path):
    config = audit_spool.parse(read_private(path))
    audit_archive.contract_valid(config, json.loads(SCHEMA.read_text(encoding='utf-8')))
    for key in ('retentionExecutable', 'policyFile', 'workDirectory'):
        absolute(config[key])
    return config


def uint(value):
    if not isinstance(value, str) or not re.fullmatch(r'0|[1-9][0-9]{0,19}', value) or int(value) > 2**64-1:
        raise MaintenanceError('SEQUENCE_INVALID')
    return int(value)


def quota(directory, config, new_archive):
    total = count = 0
    with os.scandir(directory) as entries:
        for entry in entries:
            count += 1
            if count > config['maximumWorkFiles']:
                raise MaintenanceError('WORK_FILE_LIMIT')
            info = entry.stat(follow_symlinks=False)
            if (not stat.S_ISREG(info.st_mode) or info.st_uid != os.geteuid()
                    or stat.S_IMODE(info.st_mode) != 0o600 or info.st_nlink != 1):
                raise MaintenanceError('WORK_FILE_INVALID')
            total += info.st_size
    reserve = MAX_ARCHIVE + METADATA_RESERVE if new_archive else 16384
    if count + (3 if new_archive else 1) > config['maximumWorkFiles'] or total + reserve > config['maximumWorkBytes']:
        raise MaintenanceError('WORK_CAPACITY')
    space = os.fstatvfs(directory)
    if space.f_bavail * space.f_frsize < config['minimumFreeBytes'] + reserve:
        raise MaintenanceError('WORK_FREE_SPACE')


def native(config, operation, extra, deadline):
    remaining = deadline - time.monotonic()
    if remaining <= 0:
        raise BudgetReached()
    command = [config['retentionExecutable'], operation, '--host', config['host'], '--port', str(config['port']),
               '--database', config['database'], '--username', config['username'],
               '--password-env', config['passwordEnvironment'], '--actor', config['actorId']] + extra
    child_deadline = time.monotonic() + min(remaining, config['childTimeoutSeconds'])
    # stderr contains no promised machine format; never copy it into status/logs.
    child = subprocess.Popen(command, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                             stderr=subprocess.DEVNULL, close_fds=True)
    data = bytearray()
    try:
        with selectors.DefaultSelector() as selector:
            selector.register(child.stdout, selectors.EVENT_READ)
            while selector.get_map():
                remaining = child_deadline - time.monotonic()
                if remaining <= 0:
                    raise MaintenanceError('CHILD_TIMEOUT')
                for key, _ in selector.select(min(remaining, 0.2)):
                    chunk = os.read(key.fd, 8193)
                    if not chunk:
                        selector.unregister(key.fileobj)
                    else:
                        data.extend(chunk)
                        if len(data) > 8192:
                            raise MaintenanceError('CHILD_OUTPUT_LIMIT')
        try:
            code = child.wait(timeout=max(0.001, child_deadline - time.monotonic()))
        except subprocess.TimeoutExpired:
            raise MaintenanceError('CHILD_TIMEOUT') from None
        if code:
            raise MaintenanceError('NATIVE_' + operation.upper() + '_FAILED')
        report = audit_spool.parse(data)
        fields = {'schemaVersion', 'archiveId', 'archiveSha256', 'targetSha256', 'afterSequence',
                  'recordCount', 'scannedThrough', 'hasMore', 'cleanupEnabled'}
        if (not isinstance(report, dict) or set(report) not in (fields, fields | {'retiredCount'})
                or type(report['schemaVersion']) is not int or report['schemaVersion'] != 1
                or type(report['recordCount']) is not int or not 0 <= report['recordCount'] <= 1000
                or type(report['hasMore']) is not bool or type(report['cleanupEnabled']) is not bool
                or not isinstance(report['archiveSha256'], str) or not HEX.fullmatch(report['archiveSha256'])
                or report['targetSha256'] != sha(canonical(['mysql', config['host'].lower(), config['port'], config['database']]))
                or not isinstance(report['archiveId'], str)
                or str(uuid.UUID(report['archiveId'])) != report['archiveId']
                or uint(report['scannedThrough']) < uint(report['afterSequence'])):
            raise MaintenanceError('NATIVE_REPORT_INVALID')
        if 'retiredCount' in report and (type(report['retiredCount']) is not int or not 0 <= report['retiredCount'] <= report['recordCount']):
            raise MaintenanceError('NATIVE_REPORT_INVALID')
        return report
    finally:
        if child.poll() is None:
            child.kill()
        child.wait()
        child.stdout.close()


def checkpoint(directory, identity, policy):
    try:
        raw = read_at(directory, 'state.json')
        state = audit_spool.parse(raw)
        if raw != canonical(state):
            raise MaintenanceError('CHECKPOINT_NONCANONICAL')
    except FileNotFoundError:
        state = {'schemaVersion': 1, 'recordType': 'auditMaintenanceCheckpoint', 'configurationSha256': identity,
                 'policySha256': policy, 'afterSequence': '0', 'pending': None}
        write_at(directory, 'state.json', state, True)
    fields = {'schemaVersion', 'recordType', 'configurationSha256', 'policySha256', 'afterSequence', 'pending'}
    if (not isinstance(state, dict) or set(state) != fields or type(state['schemaVersion']) is not int
            or state['schemaVersion'] != 1 or state['recordType'] != 'auditMaintenanceCheckpoint'
            or state['configurationSha256'] != identity or not isinstance(state['policySha256'], str)
            or not HEX.fullmatch(state['policySha256'])):
        raise MaintenanceError('CHECKPOINT_INVALID_OR_REBOUND')
    uint(state['afterSequence'])
    pending = state['pending']
    if pending is not None:
        if (not isinstance(pending, dict) or set(pending) != {'archiveFile', 'archiveSha256'}
                or not isinstance(pending['archiveFile'], str) or not ARCHIVE_NAME.fullmatch(pending['archiveFile'])
                or not isinstance(pending['archiveSha256'], str) or not HEX.fullmatch(pending['archiveSha256'])):
            raise MaintenanceError('CHECKPOINT_PENDING_INVALID')
    if state['policySha256'] != policy:
        if pending is not None:
            return state
        state.update(policySha256=policy, afterSequence='0')
        write_at(directory, 'state.json', state, True)
    return state


def run(config):
    if not config['enabled']:
        return {'schemaVersion': 1, 'status': 'disabled', 'reasonCode': 'CONFIG_DISABLED'}
    started = time.monotonic()
    deadline = started + config['maximumDurationSeconds']
    check_executable(config['retentionExecutable'])
    if config['passwordEnvironment'] not in os.environ:
        raise MaintenanceError('SECRET_ENVIRONMENT_MISSING')
    # The fingerprint excludes scheduling/quotas but binds the target, operator and executable.
    identity = sha(canonical({key: config[key] for key in ('host', 'port', 'database', 'username',
        'passwordEnvironment', 'retentionExecutable', 'policyFile', 'workDirectory', 'actorId')}))
    policy_hash = sha(read_private(config['policyFile'], 8192))
    summary = {'schemaVersion': 1, 'runId': str(uuid.uuid4()), 'status': 'running', 'reasonCode': '',
               'startedAt': datetime.datetime.now(datetime.timezone.utc).isoformat(timespec='milliseconds'),
               'batches': 0, 'recordCount': 0, 'retiredCount': 0, 'sweepComplete': False,
               'budgetExhausted': False, 'pendingArchive': None, 'afterSequence': '0'}
    with audit_spool.locked(config['workDirectory']) as directory:
        try:
            os.stat('identity.json', dir_fd=directory, follow_symlinks=False)
        except FileNotFoundError:
            pass
        else:
            # Do not pollute an inactive live-delivery spool with maintenance metadata.
            raise MaintenanceError('WORK_DIRECTORY_IS_DELIVERY_SPOOL')
        state = None
        try:
            quota(directory, config, False)
            state = checkpoint(directory, identity, policy_hash)
            if state['policySha256'] != policy_hash:
                raise MaintenanceError('PENDING_POLICY_CHANGED')
            for _ in range(config['maximumBatches']):
                if time.monotonic() >= deadline:
                    raise BudgetReached()
                if sha(read_private(config['policyFile'], 8192)) != policy_hash:
                    raise MaintenanceError('POLICY_CHANGED_DURING_RUN')
                quota(directory, config, state['pending'] is None)
                if state['pending'] is None:
                    name = 'batch-' + str(uuid.uuid4()) + '.json'
                    output = str(pathlib.Path(config['workDirectory']) / name)
                    report = native(config, 'archive', ['--policy', config['policyFile'], '--output', output,
                                    '--after-sequence', state['afterSequence']], deadline)
                    if report['afterSequence'] != state['afterSequence']:
                        raise MaintenanceError('ARCHIVE_CURSOR_MISMATCH')
                    if sha(read_at(directory, name, MAX_ARCHIVE)) != report['archiveSha256']:
                        raise MaintenanceError('ARCHIVE_DIGEST_MISMATCH')
                    pin = {'schemaVersion': 1, 'archiveFile': name, 'archiveSha256': report['archiveSha256'],
                           'configurationSha256': identity, 'policySha256': policy_hash}
                    write_at(directory, name + '.pin.json', pin)
                    state['pending'] = {'archiveFile': name, 'archiveSha256': report['archiveSha256']}
                    write_at(directory, 'state.json', state, True)
                pending = state['pending']
                pin = read_at(directory, pending['archiveFile'] + '.pin.json')
                if pin != canonical({'schemaVersion': 1, **pending, 'configurationSha256': identity, 'policySha256': policy_hash}):
                    raise MaintenanceError('PENDING_PIN_MISMATCH')
                if sha(read_at(directory, pending['archiveFile'], MAX_ARCHIVE)) != pending['archiveSha256']:
                    raise MaintenanceError('PENDING_ARCHIVE_CHANGED')
                arguments = ['--input', str(pathlib.Path(config['workDirectory']) / pending['archiveFile']),
                             '--expected-sha256', pending['archiveSha256']]
                verified = native(config, 'verify', arguments, deadline)
                if verified['archiveSha256'] != pending['archiveSha256'] or verified['afterSequence'] != state['afterSequence']:
                    raise MaintenanceError('PENDING_ARCHIVE_IDENTITY')
                if sha(read_private(config['policyFile'], 8192)) != policy_hash:
                    raise MaintenanceError('POLICY_CHANGED_BEFORE_PRUNE')
                retired = 0
                if verified['cleanupEnabled']:
                    result = native(config, 'prune', ['--policy', config['policyFile']] + arguments, deadline)
                    if {key: value for key, value in result.items() if key != 'retiredCount'} != verified or 'retiredCount' not in result:
                        raise MaintenanceError('PRUNE_RECEIPT_MISMATCH')
                    retired = result['retiredCount']
                if verified['hasMore'] and uint(verified['scannedThrough']) <= uint(state['afterSequence']):
                    raise MaintenanceError('SCAN_DID_NOT_ADVANCE')
                next_state = {**state, 'afterSequence': verified['scannedThrough'] if verified['hasMore'] else '0', 'pending': None}
                write_at(directory, 'state.json', next_state, True)
                state = next_state
                summary['batches'] += 1
                summary['recordCount'] += verified['recordCount']
                summary['retiredCount'] += retired
                # Pin remains in its immutable sidecar after checkpoint advancement.
                if not verified['hasMore']:
                    summary['sweepComplete'] = True
                    break
            summary['budgetExhausted'] = not summary['sweepComplete']
            summary['status'] = 'complete' if summary['sweepComplete'] else 'budget'
        except BudgetReached:
            summary.update(status='budget', budgetExhausted=True)
        except (MaintenanceError, ValueError, OSError, KeyError, TypeError):
            summary.update(status='failed', reasonCode='MAINTENANCE_STEP_FAILED')
            error = sys.exc_info()[1]
            if isinstance(error, MaintenanceError):
                summary['reasonCode'] = str(error)
        finally:
            if state is not None:
                summary['afterSequence'] = state['afterSequence']
                summary['pendingArchive'] = state['pending'] is not None
            summary['durationMs'] = max(0, int((time.monotonic() - started) * 1000))
            try:
                quota(directory, config, False)
                summary['statusPersisted'] = True
                write_at(directory, 'last-run.json', summary, True)
            except (MaintenanceError, ValueError, OSError):
                summary.update(status='failed', statusPersisted=False)
                if not summary['reasonCode']:
                    summary['reasonCode'] = 'STATUS_PERSISTENCE_FAILED'
    return summary


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--config', required=True, help='Private closed maintenance configuration')
    args = parser.parse_args(argv)
    try:
        if sys.platform != 'linux':
            raise MaintenanceError('PLATFORM_UNAVAILABLE')
        result = run(config_from(args.config))
    except BlockingIOError:
        result = {'schemaVersion': 1, 'status': 'failed', 'reasonCode': 'RUN_ALREADY_ACTIVE'}
    except (MaintenanceError, ValueError, OSError, KeyError, TypeError):
        error = sys.exc_info()[1]
        result = {'schemaVersion': 1, 'status': 'failed', 'reasonCode': str(error) if isinstance(error, MaintenanceError) else 'MAINTENANCE_CONFIGURATION_OR_STORAGE'}
    print(json.dumps(result, sort_keys=True, separators=(',', ':')))
    return 2 if result['status'] == 'failed' else 0


if __name__ == '__main__':
    sys.exit(main())
