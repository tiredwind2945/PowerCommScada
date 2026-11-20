"""Durable deployment-owned backup tasks and resumable binary uploads.

No service control or SQL lives here. Persist intent before side effects; after a
restart inspect interrupted work instead of repeating it. Authority is checked
on every operation and immediately before acknowledging durable writes.
"""
from contextlib import contextmanager
import fcntl
import hashlib
import os
from pathlib import Path
import re
import shutil
import stat
import tempfile
import time

from instance_backup import (BackupError, CHUNK, Limits, check_control, decode,
                             encode, open_regular, private_directory, sync_directory)

TERMINAL = {'completed', 'failed', 'cancelled', 'interrupted', 'pending_activation', 'waiting_nodes', 'ready'}
TRANSITIONS = {
    'created': {'preflight', 'freezing', 'cancelled', 'failed'},
    'preflight': {'preflight_complete', 'failed', 'cancelled'},
    'preflight_complete': {'freezing', 'cancelled', 'failed'},
    'freezing': {'snapshot_fixed', 'installing', 'failed'},
    'snapshot_fixed': {'compressing', 'failed', 'cancelled'},
    'compressing': {'verifying', 'failed', 'cancelled'},
    'installing': {'verifying', 'failed'},
    'verifying': {'completed', 'switching', 'failed'},
    'switching': {'pending_activation', 'failed'},
    'pending_activation': {'activating', 'rolling_back'},
    'activating': {'ready', 'waiting_nodes', 'activation_unknown'},
    'activation_unknown': {'ready', 'waiting_nodes'},
    'waiting_nodes': {'ready'},
    'rolling_back': {'completed', 'failed'},
}


def identifier(value):
    if not isinstance(value, str) or not re.fullmatch(r'[a-zA-Z0-9][a-zA-Z0-9_-]{0,127}', value):
        raise BackupError('MAINTENANCE_ID_INVALID')
    return value


def digest(value):
    if not isinstance(value, str) or not re.fullmatch(r'[a-f0-9]{64}', value):
        raise BackupError('MAINTENANCE_DIGEST_INVALID')
    return value


def atomic(path, value):
    fd, name = tempfile.mkstemp(prefix='.state-', dir=path.parent)
    try:
        with os.fdopen(fd, 'wb') as stream:
            stream.write(encode(value))
            stream.flush()
            os.fsync(stream.fileno())
        os.replace(name, path)
        sync_directory(path.parent)
    finally:
        Path(name).unlink(missing_ok=True)


class TaskStore:
    def __init__(self, directory):
        self.directory = private_directory(directory)

    @contextmanager
    def locked(self, control):
        check_control(control)
        fd = os.open(self.directory/'maintenance.lock', os.O_CREAT | os.O_RDWR | os.O_NOFOLLOW, 0o600)
        try:
            info = os.fstat(fd)
            if not stat.S_ISREG(info.st_mode) or info.st_mode & 0o077 or info.st_uid != os.geteuid():
                raise BackupError('MAINTENANCE_LOCK_INVALID')
            try:
                fcntl.flock(fd, fcntl.LOCK_EX | fcntl.LOCK_NB)
            except BlockingIOError:
                raise BackupError('MAINTENANCE_BUSY') from None
            check_control(control)
            yield
        finally:
            os.close(fd)

    def _path(self, task_id):
        return self.directory / ('task-' + identifier(task_id) + '.json')

    def _read(self, task_id):
        with open_regular(self._path(task_id)) as (stream, info):
            if info.st_mode & 0o077 or info.st_size > 1024**2 or info.st_uid != os.geteuid():
                raise BackupError('MAINTENANCE_TASK_INVALID')
            value = decode(stream.read(1024**2 + 1))
        if (not isinstance(value, dict) or value.get('schemaVersion') != 1 or value.get('id') != task_id
                or type(value.get('version')) is not int or value['version'] < 1
                or value.get('phase') not in set(TRANSITIONS) | TERMINAL):
            raise BackupError('MAINTENANCE_TASK_INVALID')
        return value

    def read(self, task_id, *, control):
        with self.locked(control):
            value = self._read(task_id)
            check_control(control)
            return value

    def create(self, request_id, kind, binding, *, control):
        """The client's stable request id is also its durable task id."""
        identifier(request_id)
        if kind not in {'backup', 'preflight', 'restore'} or not isinstance(binding, dict):
            raise BackupError('MAINTENANCE_TASK_INVALID')
        # Binding contains only deployment version / package digest / options,
        # never credentials. Exact retry returns the original task.
        if len(encode(binding)) > 65536:
            raise BackupError('MAINTENANCE_BINDING_LIMIT')
        with self.locked(control):
            if self._path(request_id).exists():
                value = self._read(request_id)
                if value['kind'] != kind or value['binding'] != binding:
                    raise BackupError('MAINTENANCE_REQUEST_CONFLICT')
                check_control(control)
                return value
            tasks = list(self.directory.glob('task-*.json'))
            if len(tasks) >= 10000:
                raise BackupError('MAINTENANCE_TASK_CAPACITY')
            for path in tasks:
                existing = self._read(path.name[5:-5])
                if existing['phase'] not in {'completed', 'failed', 'cancelled', 'ready'}:
                    raise BackupError('MAINTENANCE_UNRESOLVED_TASK')
            value = {'schemaVersion': 1, 'id': request_id, 'kind': kind, 'binding': binding,
                     'version': 1, 'phase': 'created', 'progress': 0, 'blockers': [],
                     'result': None, 'cancelRequested': False, 'createdUtc': int(time.time()),
                     'updatedUtc': int(time.time())}
            check_control(control)
            atomic(self._path(request_id), value)
            return value

    def advance(self, task_id, version, phase, *, progress=0, blockers=(), result=None, control):
        if (type(progress) is not int or not 0 <= progress <= 100 or not isinstance(blockers, (tuple, list))
                or any(not isinstance(item, str) or not re.fullmatch(r'[A-Z][A-Z0-9_]{1,127}', item) for item in blockers)
                or len(blockers) > 100 or len(encode(result)) > 65536):
            raise BackupError('MAINTENANCE_PROGRESS_INVALID')
        with self.locked(control):
            value = self._read(task_id)
            if type(version) is not int or value['version'] != version:
                raise BackupError('MAINTENANCE_VERSION_CONFLICT')
            if phase not in TRANSITIONS.get(value['phase'], set()):
                raise BackupError('MAINTENANCE_TRANSITION_INVALID')
            if value['cancelRequested'] and phase not in {'cancelled', 'failed'}:
                raise BackupError('MAINTENANCE_CANCEL_REQUESTED')
            value.update(version=version+1, phase=phase, progress=progress, blockers=list(blockers),
                         result=result, updatedUtc=int(time.time()))
            check_control(control)
            atomic(self._path(task_id), value)
            return value

    def cancel(self, task_id, version, *, control):
        with self.locked(control):
            value = self._read(task_id)
            if type(version) is not int or value['version'] != version:
                raise BackupError('MAINTENANCE_VERSION_CONFLICT')
            if value['phase'] in TERMINAL or value['phase'] in {'switching', 'activating', 'activation_unknown', 'rolling_back'}:
                raise BackupError('MAINTENANCE_CANNOT_CANCEL')
            value.update(version=version+1, cancelRequested=True, updatedUtc=int(time.time()))
            check_control(control)
            atomic(self._path(task_id), value)
            return value

    def confirm_restored_pending(self, task_id, version, result, *, control):
        """Coordinator-only reconciliation after verifying its durable switch.

        The caller must hold the process lease and verify deployment, operation,
        generation and configuration bindings. This never performs a restore.
        """
        if len(encode(result)) > 65536:
            raise BackupError('MAINTENANCE_PROGRESS_INVALID')
        with self.locked(control):
            value = self._read(task_id)
            if value['version'] != version or value['kind'] != 'restore':
                raise BackupError('MAINTENANCE_VERSION_CONFLICT')
            if value['phase'] == 'pending_activation':
                return value
            if value['phase'] not in {'switching', 'interrupted', 'failed'}:
                raise BackupError('MAINTENANCE_TRANSITION_INVALID')
            value.update(version=version+1, phase='pending_activation', progress=100,
                         blockers=[], result=result, updatedUtc=int(time.time()))
            check_control(control);atomic(self._path(task_id), value)
            return value

    def recover_interrupted(self, *, control):
        """Call only while holding the deployment coordinator process lease."""
        with self.locked(control):
            changed = []
            for path in sorted(self.directory.glob('task-*.json')):
                value = self._read(path.name[5:-5])
                if value['phase'] in TERMINAL or value['phase'] in {'preflight_complete', 'activation_unknown'}:
                    continue
                previous = value['phase']
                value.update(version=value['version']+1, phase='interrupted',
                             blockers=['MAINTENANCE_RECONCILIATION_REQUIRED'],
                             result={'interruptedPhase': previous, 'previousResult': value['result']}, updatedUtc=int(time.time()))
                atomic(path, value)
                changed.append(value)
            check_control(control)
            return changed


class UploadStore:
    def __init__(self, directory, limits=Limits()):
        self.directory = private_directory(directory)
        limits.check()
        self.limits = limits
        self.lock = TaskStore(directory)

    def _paths(self, upload_id):
        identifier(upload_id)
        return self.directory/(upload_id+'.json'), self.directory/(upload_id+'.zip')

    def _read(self, upload_id):
        metadata, data = self._paths(upload_id)
        with open_regular(metadata) as (stream, info):
            if info.st_size > 4096 or info.st_mode & 0o077 or info.st_uid != os.geteuid():
                raise BackupError('UPLOAD_STATE_INVALID')
            value = decode(stream.read(4097))
        if (not isinstance(value, dict) or value.get('schemaVersion') != 1 or value.get('id') != upload_id
                or type(value.get('size')) is not int or not 0 < value['size'] <= self.limits.archive
                or type(value.get('offset')) is not int or not 0 <= value['offset'] <= value['size']
                or value.get('phase') not in {'uploading', 'complete'}):
            raise BackupError('UPLOAD_STATE_INVALID')
        digest(value.get('sha256'))
        return value, metadata, data

    def create(self, upload_id, size, sha256, *, control):
        identifier(upload_id); digest(sha256)
        if type(size) is not int or not 0 < size <= self.limits.archive:
            raise BackupError('UPLOAD_SIZE_LIMIT')
        with self.lock.locked(control):
            metadata, data = self._paths(upload_id)
            if metadata.exists():
                value, _, _ = self._read(upload_id)
                if value['size'] != size or value['sha256'] != sha256:
                    raise BackupError('UPLOAD_REQUEST_CONFLICT')
                return value
            existing = list(self.directory.glob('*.json'))
            if len(existing) >= 4:
                raise BackupError('UPLOAD_CAPACITY')
            reserved = sum(self._read(path.stem)[0]['size'] for path in existing)
            if reserved+size > self.limits.archive or shutil.disk_usage(self.directory).free < size+64*1024**2:
                raise BackupError('UPLOAD_SPACE_INSUFFICIENT')
            # An unacknowledged empty orphan from a crash may be reused, but
            # never follow a link or truncate someone else's data.
            try:
                fd = os.open(data, os.O_WRONLY | os.O_CREAT | os.O_EXCL | os.O_NOFOLLOW, 0o600)
                os.close(fd)
            except FileExistsError:
                with open_regular(data) as (_, info):
                    if info.st_size or info.st_uid != os.geteuid() or info.st_mode & 0o077:
                        raise BackupError('UPLOAD_ORPHAN_REQUIRES_INSPECTION')
            value = {'schemaVersion': 1, 'id': upload_id, 'size': size, 'sha256': sha256,
                     'offset': 0, 'phase': 'uploading'}
            check_control(control)
            atomic(metadata, value)
            return value

    def read(self, upload_id, *, control):
        with self.lock.locked(control):
            value, _, _ = self._read(upload_id)
            check_control(control)
            return value

    def append(self, upload_id, offset, block, sha256, *, control):
        digest(sha256)
        if type(offset) is not int or offset < 0 or not isinstance(block, bytes) or not 0 < len(block) <= CHUNK:
            raise BackupError('UPLOAD_CHUNK_INVALID')
        if hashlib.sha256(block).hexdigest() != sha256:
            raise BackupError('UPLOAD_CHUNK_DIGEST_MISMATCH')
        with self.lock.locked(control):
            value, metadata, data = self._read(upload_id)
            if offset > value['offset'] or offset+len(block) > value['size']:
                raise BackupError('UPLOAD_OFFSET_CONFLICT')
            fd = os.open(data, os.O_RDWR | os.O_NOFOLLOW | os.O_NONBLOCK)
            try:
                info = os.fstat(fd)
                if not stat.S_ISREG(info.st_mode) or info.st_uid != os.geteuid() or info.st_mode & 0o077 or info.st_size < value['offset']:
                    raise BackupError('UPLOAD_FILE_INVALID')
                if offset < value['offset'] or value['phase'] == 'complete':
                    if offset+len(block) > value['offset'] or os.pread(fd, len(block), offset) != block:
                        raise BackupError('UPLOAD_RETRY_CONFLICT')
                    check_control(control)
                    return value
                os.ftruncate(fd, value['offset'])  # discard bytes not acknowledged before a crash
                os.lseek(fd, offset, os.SEEK_SET)
                view = memoryview(block)
                while view:
                    count = os.write(fd, view)
                    if count <= 0:
                        raise BackupError('UPLOAD_WRITE_FAILED')
                    view = view[count:]
                os.fsync(fd)
                check_control(control)
                value['offset'] += len(block)
                atomic(metadata, value)
                return value
            finally:
                os.close(fd)

    def complete(self, upload_id, *, control):
        with self.lock.locked(control):
            value, metadata, data = self._read(upload_id)
            if value['offset'] != value['size']:
                raise BackupError('UPLOAD_INCOMPLETE')
            sha = hashlib.sha256()
            with open_regular(data) as (stream, info):
                if info.st_size != value['size']:
                    raise BackupError('UPLOAD_SIZE_MISMATCH')
                while block := stream.read(CHUNK):
                    check_control(control)
                    sha.update(block)
            if sha.hexdigest() != value['sha256']:
                raise BackupError('UPLOAD_DIGEST_MISMATCH')
            check_control(control)
            value['phase'] = 'complete'
            atomic(metadata, value)
            return value

    def discard(self, upload_id, expected_sha256, *, control, unreferenced):
        """Explicit cleanup after the coordinator proves no task uses this upload."""
        digest(expected_sha256)
        with self.lock.locked(control):
            value, metadata, data = self._read(upload_id)
            if value['sha256'] != expected_sha256:
                raise BackupError('UPLOAD_REQUEST_CONFLICT')
            check_control(unreferenced)
            check_control(control)
            data.unlink()
            metadata.unlink()
            sync_directory(self.directory)
