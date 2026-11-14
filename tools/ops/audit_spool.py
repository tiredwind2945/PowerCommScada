#!/usr/bin/env python3
"""Offline verified copy/restore of audit delivery sidecars. Run as the service owner.
The same directory lock as the server excludes concurrent delivery. Copy to a new
private directory; never merge into a running instance or rebind instance IDs.
"""
import argparse
import contextlib
import datetime
import fcntl
import hashlib
import json
import os
import pathlib
import re
import stat
import sys
import audit_archive

MAX_FILE = 32768
MAX_FILES = 4096
MAX_BYTES = 1024 * 1024 * 1024
IDENTIFIER = re.compile(r'[A-Za-z0-9][A-Za-z0-9_.:-]{0,63}')


def open_directory(path):
    path = pathlib.Path(path)
    if not path.is_absolute() or '..' in path.parts:
        raise ValueError('private absolute directory required')
    fd = os.open('/', os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW)
    try:
        for part in path.parts[1:]:
            next_fd = os.open(part, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW, dir_fd=fd)
            os.close(fd)
            fd = next_fd
            info = os.fstat(fd)
            if info.st_uid not in (0, os.geteuid()) or (info.st_mode & 0o022 and not (info.st_uid == 0 and info.st_mode & stat.S_ISVTX)):
                raise ValueError('unsafe parent directory')
        info = os.fstat(fd)
        if info.st_uid != os.geteuid() or stat.S_IMODE(info.st_mode) != 0o700:
            raise ValueError('directory must be owned by service user with mode 0700')
        return fd
    except BaseException:
        os.close(fd)
        raise


def read_file(directory, name):
    fd = os.open(name, os.O_RDONLY | os.O_NOFOLLOW | os.O_NONBLOCK, dir_fd=directory)
    with os.fdopen(fd, 'rb') as stream:
        info = os.fstat(stream.fileno())
        if not stat.S_ISREG(info.st_mode) or info.st_uid != os.geteuid() or stat.S_IMODE(info.st_mode) != 0o600 or info.st_nlink != 1 or info.st_size > MAX_FILE:
            raise ValueError('unsafe spool file')
        data = stream.read(MAX_FILE + 1)
        if len(data) > MAX_FILE:
            raise ValueError('spool file limit')
        return data


def parse(data):
    def unique(pairs):
        result = {}
        for key, value in pairs:
            if key in result:
                raise ValueError('duplicate JSON key')
            result[key] = value
        return result
    return json.loads(data, object_pairs_hook=unique)


@contextlib.contextmanager
def locked(path):
    directory = open_directory(path)
    lock = -1
    try:
        lock = os.open('journal.lock', os.O_RDWR | os.O_CREAT | os.O_NOFOLLOW | os.O_NONBLOCK, 0o600, dir_fd=directory)
        info = os.fstat(lock)
        if not stat.S_ISREG(info.st_mode) or info.st_uid != os.geteuid() or stat.S_IMODE(info.st_mode) != 0o600 or info.st_nlink != 1:
            raise ValueError('unsafe spool lock')
        fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        yield directory
    finally:
        if lock >= 0:
            os.close(lock)
        os.close(directory)


def snapshot(directory, instance, journal):
    if not IDENTIFIER.fullmatch(instance) or not IDENTIFIER.fullmatch(journal):
        raise ValueError('invalid instance or journal')
    names = []
    with os.scandir(directory) as scan:
        for entry in scan:
            if entry.name == 'journal.lock':
                continue
            names.append(entry.name)
            if len(names) > MAX_FILES + 1:
                raise ValueError('spool file count limit')
    if 'identity.json' not in names:
        raise ValueError('spool identity missing')
    identity = read_file(directory, 'identity.json')
    expected_identity = {'schemaVersion': 1, 'instanceId': instance, 'journalId': journal}
    if parse(identity) != expected_identity or identity != audit_archive.canonical(expected_identity):
        raise ValueError('spool belongs to another instance or journal')
    files = [('identity.json', identity)]
    total = 0
    seen = set()
    for name in sorted(set(names) - {'identity.json'}):
        if not re.fullmatch(r'[0-9]{20}\.json', name):
            raise ValueError('unfinished or unknown spool file')
        data = read_file(directory, name)
        record = parse(data)
        if data != audit_archive.canonical(record):
            raise ValueError('noncanonical delivery envelope')
        if not isinstance(record, dict) or set(record) != {'schemaVersion', 'instanceId', 'journalId', 'order', 'queuedAt', 'record', 'payloadSha256'} or type(record['schemaVersion']) is not int or record['schemaVersion'] != 1:
            raise ValueError('invalid delivery envelope')
        order = audit_archive.integer(record['order'])
        if order == 0 or order == 2**64-1 or name != f'{order:020}.json' or record['instanceId'] != instance or record['journalId'] != journal:
            raise ValueError('delivery identity mismatch')
        timestamp = record['queuedAt']
        if not isinstance(timestamp, str) or not re.fullmatch(r'\d{4}-\d{2}-\d{2}T\d{2}:\d{2}:\d{2}\.\d{3}Z', timestamp):
            raise ValueError('invalid queue time')
        datetime.datetime.fromisoformat(timestamp.replace('Z', '+00:00'))
        if not record['payloadSha256']:
            raise ValueError('unverified spool record')
        audit_archive.record_valid({'sequence': record['order'], 'event': record['record'], 'payloadSha256': record['payloadSha256']})
        stable = record['record']['stableId']
        if stable in seen:
            raise ValueError('duplicate stable event ID')
        seen.add(stable)
        total += len(data)
        if total > MAX_BYTES:
            raise ValueError('spool byte limit')
        files.append((name, data))
    digest = hashlib.sha256()
    for name, data in files:
        digest.update(name.encode() + b'\0' + data + b'\0')
    return files, {'schemaVersion': 1, 'instanceId': instance, 'journalId': journal,
                   'recordCount': len(files)-1, 'spoolBytes': total, 'sha256': digest.hexdigest()}


def inspect(path, instance, journal, expected=None):
    with locked(path) as directory:
        _, report = snapshot(directory, instance, journal)
        if expected is not None and report['sha256'] != expected:
            raise ValueError('spool backup digest mismatch')
        return report


def copy_verified(source, destination, instance, journal, expected=None):
    with locked(source) as directory:
        files, report = snapshot(directory, instance, journal)
        if expected is not None and report['sha256'] != expected:
            raise ValueError('spool backup digest mismatch')
        destination = pathlib.Path(destination)
        if not destination.is_absolute() or destination.name in ('', '.', '..'):
            raise ValueError('new absolute destination required')
        parent = open_directory(destination.parent)
        try:
            os.mkdir(destination.name, 0o700, dir_fd=parent)
            os.fsync(parent)
        finally:
            os.close(parent)
        with locked(destination) as target:
            marker = '.pending-backup.tmp'
            fd = os.open(marker, os.O_WRONLY | os.O_CREAT | os.O_EXCL | os.O_NOFOLLOW, 0o600, dir_fd=target)
            os.fsync(fd)
            os.close(fd)
            os.fsync(target)
            for name, data in files:
                fd = os.open(name, os.O_WRONLY | os.O_CREAT | os.O_EXCL | os.O_NOFOLLOW, 0o600, dir_fd=target)
                with os.fdopen(fd, 'wb') as stream:
                    stream.write(data)
                    stream.flush()
                    os.fsync(stream.fileno())
            os.fsync(target)
            os.unlink(marker, dir_fd=target)
            os.fsync(target)
            _, verified = snapshot(target, instance, journal)
            if verified != report:
                raise ValueError('backup verification failed')
        return report


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action', choices=['verify', 'copy'])
    parser.add_argument('directory', type=pathlib.Path)
    parser.add_argument('--instance', required=True)
    parser.add_argument('--journal', choices=['runtime', 'connections', 'performance', 'network'], required=True)
    parser.add_argument('--destination', type=pathlib.Path)
    parser.add_argument('--expected-sha256')
    args = parser.parse_args()
    if args.action == 'copy':
        if args.destination is None:
            parser.error('copy requires --destination')
        report = copy_verified(args.directory, args.destination, args.instance, args.journal, args.expected_sha256)
    else:
        report = inspect(args.directory, args.instance, args.journal, args.expected_sha256)
    print(json.dumps(report, ensure_ascii=False))


if __name__ == '__main__':
    try:
        main()
    except (ValueError, OSError, TypeError, KeyError):
        print('审计缓冲未通过离线核验，未覆盖既有目录；检查服务是否已停止及输入完整性。', file=sys.stderr)
        sys.exit(1)
