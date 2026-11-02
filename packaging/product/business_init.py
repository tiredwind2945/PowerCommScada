#!/usr/bin/env python3
"""Provision an empty first-business store and one bounded bootstrap grant.

The caller must authenticate the administrator independently and pass its actual
subject ID and authorization version. This module never handles credentials.
Partial operations intentionally remain on disk and must be investigated.
"""
from __future__ import annotations

from datetime import datetime, timedelta, timezone
import fcntl
import json
import os
from pathlib import Path
import re
import secrets
import stat

_ID = re.compile(r'^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$')
_FLAGS = os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW | os.O_CLOEXEC


def _id(value):
    if not isinstance(value, str) or not _ID.fullmatch(value):
        raise ValueError('Invalid identifier')
    return value


def _open_directory(path, uid, *, final_private):
    path = Path(path)
    if not path.is_absolute() or '..' in path.parts or path == Path('/'):
        raise ValueError('Invalid store directory')
    fd = os.open('/', _FLAGS)
    try:
        for part in path.parts[1:]:
            following = os.open(part, _FLAGS, dir_fd=fd)
            os.close(fd)
            fd = following
            info = os.fstat(fd)
            if (info.st_uid not in (0, uid) or
                (info.st_mode & 0o022 and not (info.st_uid == 0 and info.st_mode & stat.S_ISVTX))):
                raise ValueError('Unsafe directory ownership or permissions')
        info = os.fstat(fd)
        if final_private and (info.st_uid != uid or stat.S_IMODE(info.st_mode) != 0o700):
            raise ValueError('Store directory must be private and owned by service user')
        return fd
    except BaseException:
        os.close(fd)
        raise


def _write_new(directory_fd, name, data, uid, gid):
    flags = os.O_WRONLY | os.O_CREAT | os.O_EXCL | os.O_NOFOLLOW | os.O_CLOEXEC
    fd = os.open(name, flags, 0o600, dir_fd=directory_fd)
    try:
        os.fchmod(fd, 0o600)
        if os.geteuid() == 0:
            os.fchown(fd, uid, gid)
        elif (uid, gid) != (os.geteuid(), os.getegid()):
            raise ValueError('Cannot create files for another service account')
        with os.fdopen(fd, 'wb', closefd=False) as stream:
            stream.write(data)
            stream.flush()
            os.fsync(stream.fileno())
    finally:
        os.close(fd)


def _json(value):
    return (json.dumps(value, ensure_ascii=True, separators=(',', ':')) + '\n').encode('ascii')


def _identity(uid, gid):
    if type(uid) is not int or type(gid) is not int or uid < 0 or gid < 0:
        raise ValueError('Invalid service account')
    if os.geteuid() != 0 and (uid, gid) != (os.geteuid(), os.getegid()):
        raise ValueError('Cannot provision for another service account')


def provision_empty(directory, instance_id, *, uid=None, gid=None):
    """Create a fresh private store only; never adopt an existing directory."""
    instance_id = _id(instance_id)
    uid = os.geteuid() if uid is None else uid
    gid = os.getegid() if gid is None else gid
    _identity(uid, gid)
    path = Path(directory)
    parent_fd = _open_directory(path.parent, uid, final_private=False)
    try:
        os.mkdir(path.name, 0o700, dir_fd=parent_fd)
        fd = os.open(path.name, _FLAGS, dir_fd=parent_fd)
        try:
            os.fchmod(fd, 0o700)
            if os.geteuid() == 0:
                os.fchown(fd, uid, gid)
            _write_new(fd, 'state.lock', b'', uid, gid)
            _write_new(fd, 'state.json', _json({'schemaVersion': 1, 'instanceId': instance_id,
                        'business': '', 'version': '0', 'operations': []}), uid, gid)
            os.fsync(fd)
        finally:
            os.close(fd)
        os.fsync(parent_fd)
    finally:
        os.close(parent_fd)


def _read_private(fd, name, uid):
    file_fd = os.open(name, os.O_RDONLY | os.O_NOFOLLOW | os.O_CLOEXEC | os.O_NONBLOCK, dir_fd=fd)
    try:
        info = os.fstat(file_fd)
        if (not stat.S_ISREG(info.st_mode) or info.st_uid != uid or
                stat.S_IMODE(info.st_mode) != 0o600 or info.st_nlink != 1 or info.st_size > 512 * 1024):
            raise ValueError('Unsafe store file')
        with os.fdopen(file_fd, 'rb', closefd=False) as stream:
            data = stream.read(512 * 1024 + 1)
        if len(data) > 512 * 1024:
            raise ValueError('Store file exceeds size limit')
        return data
    finally:
        os.close(file_fd)


def _unique_object(pairs):
    result = {}
    for key, value in pairs:
        if key in result:
            raise ValueError('Duplicate state key')
        result[key] = value
    return result


def _time(value):
    return value.strftime('%Y-%m-%dT%H:%M:%S.') + f'{value.microsecond // 1000:03d}Z'


def grant_first_admin(directory, instance_id, subject_id, authz_version, *, uid=None, gid=None,
                      valid_for_seconds=86400):
    """Create one grant from externally authenticated identity, once, under state.lock.

    The durable intent is written before the grant and a result after it. If this
    function raises, inspect the original store and intent before any recovery.
    """
    instance_id, subject_id = _id(instance_id), _id(subject_id)
    if (not isinstance(authz_version, str) or not re.fullmatch(r'[1-9][0-9]{0,19}', authz_version)
            or int(authz_version) > 2**64 - 1):
        raise ValueError('Invalid authorization version')
    if type(valid_for_seconds) is not int or not 1 <= valid_for_seconds <= 86400:
        raise ValueError('Grant lifetime must be between 1 second and 24 hours')
    uid = os.geteuid() if uid is None else uid
    gid = os.getegid() if gid is None else gid
    _identity(uid, gid)
    directory_fd = _open_directory(directory, uid, final_private=True)
    lock_fd = None
    try:
        lock_fd = os.open('state.lock', os.O_RDWR | os.O_NOFOLLOW | os.O_CLOEXEC | os.O_NONBLOCK, dir_fd=directory_fd)
        info = os.fstat(lock_fd)
        if (not stat.S_ISREG(info.st_mode) or info.st_uid != uid or
                stat.S_IMODE(info.st_mode) != 0o600 or info.st_nlink != 1 or info.st_size > 512 * 1024):
            raise ValueError('Unsafe state lock')
        fcntl.flock(lock_fd, fcntl.LOCK_EX | fcntl.LOCK_NB)
        state = json.loads(_read_private(directory_fd, 'state.json', uid), object_pairs_hook=_unique_object)
        if state != {'schemaVersion': 1, 'instanceId': instance_id, 'business': '', 'version': '0', 'operations': []} or type(state['schemaVersion']) is not int:
            raise ValueError('Store is not a fresh, unconfigured instance')
        # Both names remain permanently occupied after a partial operation.
        for name in ('grants.json', 'grant-intent.json', 'grant-result.json'):
            try:
                os.stat(name, dir_fd=directory_fd, follow_symlinks=False)
            except FileNotFoundError:
                continue
            raise ValueError('Grant already exists or an earlier attempt requires inspection')
        now = datetime.now(timezone.utc)
        grant_id = 'bootstrap-' + secrets.token_hex(16)
        grant = {'grantId': grant_id, 'instanceId': instance_id, 'subjectId': subject_id,
                 'permission': 'deployment.manage', 'authzVersion': authz_version,
                 'validFrom': _time(now), 'validUntil': _time(now + timedelta(seconds=valid_for_seconds)),
                 'enabled': True}
        audit = {'schemaVersion': 1, 'action': 'first-business-grant', 'instanceId': instance_id,
                 'subjectId': subject_id, 'authzVersion': authz_version, 'grantId': grant_id,
                 'validFrom': grant['validFrom'], 'validUntil': grant['validUntil'],
                 'operatorUid': os.getuid(), 'result': 'intent'}
        _write_new(directory_fd, 'grant-intent.json', _json(audit), uid, gid)
        os.fsync(directory_fd)
        # File becomes visible atomically, without replacing an existing file.
        temp_name = '.grant-' + secrets.token_hex(16)
        _write_new(directory_fd, temp_name, _json({'schemaVersion': 1, 'instanceId': instance_id, 'grants': [grant]}), uid, gid)
        os.link(temp_name, 'grants.json', src_dir_fd=directory_fd, dst_dir_fd=directory_fd, follow_symlinks=False)
        os.unlink(temp_name, dir_fd=directory_fd)
        os.fsync(directory_fd)
        _write_new(directory_fd, 'grant-result.json', _json({**audit, 'result': 'issued'}), uid, gid)
        os.fsync(directory_fd)
        return {'grantId': grant_id, 'validUntil': grant['validUntil']}
    finally:
        if lock_fd is not None:
            os.close(lock_fd)
        os.close(directory_fd)
