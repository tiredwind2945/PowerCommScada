"""Deployment-owned host capture and isolated file reconstruction.

Never accepts an upload-provided source or destination directory. Captured files
are facts; this module cannot grant activation or authorize restored queues.
"""
from dataclasses import dataclass
import hashlib
import os
from pathlib import Path
import re
import shutil
import stat
import tempfile

from instance_backup import (BackupError, CHUNK, Limits, Source, check_control,
                             decode, decimal, encode, fields, open_regular,
                             private_directory, safe_name, sync_directory)
from instance_storage import snapshot_sqlite
import runtime

FORMAT = 'powercommscada.host-files'
ROOT_IDS = {'forward-state', 'business-selection', 'audit-journal'}
CONFIG_FIELDS = {'schemaVersion', 'http', 'identity', 'forwardIngress', 'control',
                 'businessPresentation', 'businessSelection', 'auditJournal',
                 'auditArchiveRead', 'patrolUdpSimulation', 'cadConversion', 'pdfImport'}
SEGMENT_BYTES = 64 * 1024**2
MAX_CATALOG = 1024**2


@dataclass(frozen=True)
class HostPlan:
    roots: dict
    credentials: dict
    configuration: dict
    coverage: dict
    deployment: dict


def relative_name(value):
    # Original product names may contain Unicode. They never enter ZIP names.
    if (not isinstance(value, str) or not value or len(value) > 512
            or '\\' in value or ':' in value or any(ord(c) < 32 for c in value)
            or any(p in {'', '.', '..'} for p in value.split('/'))):
        raise BackupError('HOST_RELATIVE_PATH_INVALID')
    return value


def _read_private(path):
    with open_regular(Path(path)) as (stream, info):
        if (info.st_size > 2*1024**2 or info.st_mode & 0o077
                or info.st_uid != os.geteuid()):
            raise BackupError('HOST_PRIVATE_FILE_INVALID')
        return stream.read(2*1024**2+1)


def plan_deployment(record, *, control):
    if record.get('schemaVersion') in {4, 5}:
        raise BackupError('SQLITE_INSTANCE_REQUIRES_ITS_OWN_BACKUP_AND_RECOVERY_WORKFLOW')
    """Closed coverage: newly introduced persistence/config needs registration."""
    check_control(control)
    data = private_directory(Path(record['dataDir']))
    roots, credentials, configuration = {}, {}, {}
    for component in record['components']:
        private_directory(data/component.lower())
        configuration[component] = runtime.configuration(record, component)
    scada = configuration.get('Scada', {})
    if set(scada) - CONFIG_FIELDS:
        raise BackupError('HOST_CONFIGURATION_COVERAGE_MISSING')
    # Archive manifests can refer to storage outside this host. No blanket copy.
    if scada.get('auditArchiveRead'):
        raise BackupError('HOST_AUDIT_ARCHIVE_PARTICIPANT_REQUIRED')
    if 'Forward' in configuration:
        roots['forward-state'] = data/'forward'
    for section, role in [('businessSelection', 'business-selection'), ('auditJournal', 'audit-journal')]:
        if scada.get(section):
            roots[role] = private_directory(Path(scada[section]['directory']))
    for first, path in roots.items():
        for second, other in roots.items():
            if first != second and (path == other or path.is_relative_to(other)):
                raise BackupError('HOST_ROOTS_OVERLAP')
        if path == data or data.is_relative_to(path):
            raise BackupError('HOST_ROOT_TOO_BROAD')
    # The SCADA data root is an envelope, not an unbounded catch-all participant.
    def covered(path):
        if path in roots.values():
            return
        if path.is_symlink() or not path.is_dir():
            raise BackupError('HOST_DIRECTORY_COVERAGE_MISSING')
        if not any(root.is_relative_to(path) for root in roots.values()):
            if path != data/'scada':
                raise BackupError('HOST_DIRECTORY_COVERAGE_MISSING')
        for child in path.iterdir():
            covered(child)
    for child in data.iterdir():
        if child.name in {'.runtime', '.maintenance'}:
            private_directory(child)
            continue
        if child.name not in {'scada', 'forward'}:
            raise BackupError('HOST_DIRECTORY_COVERAGE_MISSING')
        covered(child)
    identity = scada.get('identity', {})
    peppers = identity.get('passwordPepperSecretRefs', {})
    if identity.get('enabled') and not peppers:
        raise BackupError('HOST_ACCOUNT_DEPENDENCY_MISSING')
    environment = runtime.secrets_environment(Path(record['configRefs']['scadaSecrets'])) if peppers else {}
    pepper_values = {}
    for stable, ref in sorted(peppers.items()):
        if (not isinstance(stable, str) or not re.fullmatch(r'[A-Za-z0-9][A-Za-z0-9._:-]{0,127}', stable)
                or not isinstance(ref, str) or not re.fullmatch(r'env:POWERCOMM[A-Za-z0-9_]*', ref)
                or not environment.get(ref[4:])):
            raise BackupError('HOST_ACCOUNT_DEPENDENCY_MISSING')
        pepper_values[stable] = environment[ref[4:]]
    if pepper_values:
        credentials['password-peppers'] = encode({'schemaVersion': 1, 'values': pepper_values})
    ingress = scada.get('forwardIngress', {})
    for key in ('serverCertificatePath', 'serverPrivateKeyPath', 'caCertificatePath'):
        if ingress.get(key):
            credentials['scada-'+key] = _read_private(ingress[key])
        elif ingress.get('enabled'):
            raise BackupError('HOST_TLS_DEPENDENCY_MISSING')
    forward = configuration.get('Forward', {})
    for key in ('caFile', 'certificateFile', 'privateKeyFile'):
        if forward:
            credentials['forward-'+key] = _read_private(forward['scada'][key])
    if any(not value for value in credentials.values()):
        raise BackupError('HOST_CREDENTIAL_EMPTY')
    check_control(control)
    return HostPlan(roots, credentials, configuration,
                    {'participants': sorted(roots), 'excludedRoots': ['.runtime', '.maintenance'],
                     'schemaVersion': 1},
                    {key: record[key] for key in ('schemaVersion', 'scenario', 'role', 'components',
                                                  'productVersion', 'packageId')})


def _inventory(root, limit):
    """Bounded traversal; no links, hard links, special files or hidden skips."""
    result = {}
    def walk(path):
        with os.scandir(path) as children:
            for child in children:
                name = relative_name(str(Path(child.path).relative_to(root)))
                info = child.stat(follow_symlinks=False)
                if len(result) >= limit:
                    raise BackupError('HOST_ENTRY_LIMIT')
                if not (stat.S_ISDIR(info.st_mode) or stat.S_ISREG(info.st_mode)) or (
                        stat.S_ISREG(info.st_mode) and info.st_nlink != 1):
                    raise BackupError('HOST_SOURCE_TYPE_INVALID')
                result[name] = (stat.S_IFMT(info.st_mode), info.st_dev, info.st_ino,
                                info.st_size, info.st_mtime_ns, info.st_ctime_ns)
                if stat.S_ISDIR(info.st_mode):
                    walk(Path(child.path))
    private_directory(root)
    walk(root)
    return result


def _exclusion(role, name, inventory):
    if name.endswith(('-wal', '-shm')):
        if name[:-4] not in inventory:
            raise BackupError('HOST_ORPHAN_SQLITE_SIDECAR')
        return 'sqlite_snapshot_sidecar'
    locks = {'forward-state': {'forwarder.lock'}, 'business-selection': {'state.lock', 'grants.json'},
             'audit-journal': {'runtime/journal.lock', 'performance/journal.lock'}}
    if name in locks.get(role, set()):
        return 'ephemeral_authority' if name == 'grants.json' else 'process_lock'
    return None


def capture_host(plan, destination, *, control, maintenance, limits=Limits()):
    """Freeze all registered host roots, already stopped by the coordinator.

    Source trees are re-inventoried and every unchanged regular file is checked
    during copy. SQLite sidecars are represented by the backup API snapshot.
    The caller keeps maintenance exclusion through database + host capture.
    """
    limits.check()
    destination = Path(destination)
    private_directory(destination.parent)
    for root in plan.roots.values():
        if destination == root or destination.is_relative_to(root) or root.is_relative_to(destination):
            raise BackupError('HOST_SNAPSHOT_NOT_ISOLATED')
    check_control(control); check_control(maintenance)
    destination.mkdir(mode=0o700)  # Never reuse or overwrite an existing candidate.
    try:
        (destination/'files/host').mkdir(parents=True, mode=0o700)
        (destination/'files').chmod(0o700)
        (destination/'credentials/host').mkdir(parents=True, mode=0o700)
        (destination/'credentials').chmod(0o700)
        items, directories, excluded, sources = [], [], [], []
        total = 0
        def copy_file(source, role, name, kind, credential=None):
            nonlocal total
            file_sha, segments, size = hashlib.sha256(), [], 0
            with open_regular(source) as (stream, before):
                if total + before.st_size > limits.total:
                    raise BackupError('HOST_SIZE_LIMIT')
                while size < before.st_size:
                    check_control(control); check_control(maintenance)
                    if len(sources) >= limits.entries-2:
                        raise BackupError('HOST_ENTRY_LIMIT')
                    entry = ('credentials/host/' if kind == 'credential' else 'files/host/') + f'{len(sources):08d}.bin'
                    target = destination/entry
                    segment_sha, segment_bytes = hashlib.sha256(), 0
                    with target.open('xb') as output:
                        os.chmod(target, 0o600)
                        while segment_bytes < min(SEGMENT_BYTES, limits.entry) and size < before.st_size:
                            check_control(control); check_control(maintenance)
                            block = stream.read(min(CHUNK, min(SEGMENT_BYTES, limits.entry)-segment_bytes, before.st_size-size))
                            if not block:
                                raise BackupError('HOST_SOURCE_CHANGED')
                            output.write(block); file_sha.update(block); segment_sha.update(block)
                            size += len(block); segment_bytes += len(block)
                        output.flush(); os.fsync(output.fileno())
                    segments.append({'path': entry, 'size': str(segment_bytes), 'sha256': segment_sha.hexdigest()})
                    sources.append(Source(target, entry, kind))
                after = os.fstat(stream.fileno())
                if stream.read(1) or (before.st_size, before.st_mtime_ns, before.st_ctime_ns) != (size, after.st_mtime_ns, after.st_ctime_ns):
                    raise BackupError('HOST_SOURCE_CHANGED')
            total += size
            items.append({'root': role, 'name': name, 'kind': kind, 'credential': credential,
                          'size': str(size), 'sha256': file_sha.hexdigest(), 'segments': segments})
        inventories = {role: _inventory(root, limits.entries) for role, root in plan.roots.items()}
        for role, root in sorted(plan.roots.items()):
            inventory = inventories[role]
            sqlite_names = set()
            for name, info in sorted(inventory.items()):
                if info[0] == stat.S_IFDIR:
                    directories.append({'root': role, 'name': name})
                    continue
                reason = _exclusion(role, name, inventory)
                if reason:
                    excluded.append({'root': role, 'name': name, 'reason': reason})
                    continue
                with open_regular(root/name) as (stream, _):
                    sqlite = stream.read(16) == b'SQLite format 3\0'
                if sqlite:
                    sqlite_names.add(name)
                    with tempfile.TemporaryDirectory(prefix='.sqlite-', dir=destination) as temp:
                        fixed = Path(temp)/'snapshot'
                        snapshot_sqlite(root/name, fixed, maximum_bytes=limits.total-total, control=control, stopped=maintenance)
                        copy_file(fixed, role, name, 'sqlite')
                else:
                    if name.endswith(('.db', '.sqlite', '-journal')):
                        raise BackupError('HOST_SQLITE_FORMAT_INVALID')
                    copy_file(root/name, role, name, 'resource')
            for entry in excluded:
                if entry['root'] == role and entry['reason'] == 'sqlite_snapshot_sidecar' and entry['name'][:-4] not in sqlite_names:
                    raise BackupError('HOST_ORPHAN_SQLITE_SIDECAR')
        for name, content in sorted(plan.credentials.items()):
            with tempfile.TemporaryDirectory(prefix='.secret-', dir=destination) as temp:
                raw = Path(temp)/'value'; raw.write_bytes(content); raw.chmod(0o600)
                copy_file(raw, 'credentials', name, 'credential', name)
        check_control(control); check_control(maintenance)
        if any(_inventory(root, limits.entries) != inventories[role] for role, root in plan.roots.items()):
            raise BackupError('HOST_SOURCE_CHANGED')
        catalog = {'format': FORMAT, 'version': 1, 'coverage': plan.coverage,
                   'deployment': plan.deployment, 'sourceConfiguration': plan.configuration,
                   'roots': sorted(plan.roots), 'directories': directories, 'excluded': excluded, 'files': items,
                   'activationEligible': False}
        content = encode(catalog)
        if len(content) > min(MAX_CATALOG, limits.manifest) or total+len(content) > limits.total:
            raise BackupError('HOST_CATALOG_LIMIT')
        path = destination/'files/host/catalog.json'
        with path.open('xb') as stream:
            path.chmod(0o600); stream.write(content); stream.flush(); os.fsync(stream.fileno())
        sources.append(Source(path, 'files/host/catalog.json', 'resource'))
        for path in (destination/'files/host', destination/'credentials/host', destination/'files', destination/'credentials', destination):
            sync_directory(path)
        return catalog, sources
    except BaseException:
        shutil.rmtree(destination)
        raise


def restore_host(directory, destination, *, control, limits=Limits()):
    """Full readback into a new quarantined directory. Never starts consumers.

    directory is the already verified/extracted ZIP. No source configuration is
    installed, no absolute source path or env variable becomes target authority.
    """
    limits.check()
    directory = private_directory(directory)
    destination = Path(destination)
    private_directory(destination.parent)
    if destination == directory or destination.is_relative_to(directory) or directory.is_relative_to(destination):
        raise BackupError('HOST_RESTORE_NOT_ISOLATED')
    check_control(control)
    with open_regular(directory/'files/host/catalog.json') as (stream, info):
        if info.st_size > min(MAX_CATALOG, limits.manifest):
            raise BackupError('HOST_CATALOG_LIMIT')
        catalog = decode(stream.read(MAX_CATALOG+1))
    fields(catalog, ('format', 'version', 'coverage', 'deployment', 'sourceConfiguration', 'roots',
                     'directories', 'excluded', 'files', 'activationEligible'))
    if (catalog['format'] != FORMAT or type(catalog['version']) is not int or catalog['version'] != 1
            or catalog['activationEligible'] is not False or not isinstance(catalog['roots'], list)
            or any(not isinstance(role, str) or role not in ROOT_IDS for role in catalog['roots'])
            or len(set(catalog['roots'])) != len(catalog['roots'])):
        raise BackupError('HOST_CATALOG_INVALID')
    for key in ('files', 'directories', 'excluded'):
        if not isinstance(catalog[key], list) or len(catalog[key]) > limits.entries:
            raise BackupError('HOST_CATALOG_INVALID')
    claimed, segment_paths, total, normalized = set(), set(), 0, []
    def claim(role, name):
        if role not in catalog['roots'] + ['credentials']:
            raise BackupError('HOST_ROOT_INVALID')
        relative_name(name)
        full = role + '/' + name
        if full in claimed:
            raise BackupError('HOST_DUPLICATE_PATH')
        claimed.add(full)
        return full
    for entry in catalog['directories']:
        fields(entry, ('root', 'name'))
        claim(entry['root'], entry['name'])
    file_paths = set()
    for entry in catalog['files']:
        fields(entry, ('root', 'name', 'kind', 'credential', 'size', 'sha256', 'segments'))
        full = claim(entry['root'], entry['name']); file_paths.add(full)
        if entry['kind'] not in {'resource', 'sqlite', 'credential'}:
            raise BackupError('HOST_KIND_INVALID')
        if (entry['kind'] == 'credential') != (entry['root'] == 'credentials'):
            raise BackupError('HOST_CREDENTIAL_INVALID')
        if entry['credential'] != (entry['name'] if entry['kind'] == 'credential' else None):
            raise BackupError('HOST_CREDENTIAL_INVALID')
        size = decimal(entry['size']); total += size
        if total > limits.total or not isinstance(entry['segments'], list) or len(entry['segments']) > limits.entries:
            raise BackupError('HOST_SIZE_LIMIT')
        if not isinstance(entry['sha256'], str) or not re.fullmatch('[a-f0-9]{64}', entry['sha256']):
            raise BackupError('HOST_DIGEST_INVALID')
        count = 0
        for segment in entry['segments']:
            fields(segment, ('path', 'size', 'sha256'))
            path = safe_name(segment['path'])
            prefix = 'credentials/host/' if entry['kind'] == 'credential' else 'files/host/'
            if not re.fullmatch(re.escape(prefix)+r'[0-9]{8}\.bin', path) or path in segment_paths:
                raise BackupError('HOST_SEGMENT_INVALID')
            segment_paths.add(path)
            amount = decimal(segment['size']); count += amount
            if amount < 1 or amount > limits.entry or len(segment_paths) >= limits.entries:
                raise BackupError('HOST_SIZE_LIMIT')
            if not isinstance(segment['sha256'], str) or not re.fullmatch('[a-f0-9]{64}', segment['sha256']):
                raise BackupError('HOST_DIGEST_INVALID')
        if count != size:
            raise BackupError('HOST_SIZE_MISMATCH')
        normalized.append((full, entry))
    if any(str(parent) in file_paths for path in claimed for parent in Path(path).parents):
        raise BackupError('HOST_PATH_COLLISION')
    actual = set()
    for base in ('files/host', 'credentials/host'):
        folder = directory/base
        if not folder.exists():
            continue
        for name, info in _inventory(folder, limits.entries).items():
            if info[0] != stat.S_IFREG:
                raise BackupError('HOST_SEGMENT_INVALID')
            actual.add(base+'/'+name)
    if actual != segment_paths | {'files/host/catalog.json'}:
        raise BackupError('HOST_UNDECLARED_FILE')
    destination.mkdir(mode=0o700)
    try:
        for role in catalog['roots'] + ['credentials']:
            (destination/role).mkdir(mode=0o700)
        def make_private_parents(path):
            for parent in [*reversed(path.parents), path]:
                if parent.is_relative_to(destination) and not parent.exists():
                    parent.mkdir(mode=0o700)
        for entry in sorted(catalog['directories'], key=lambda value: value['name'].count('/')):
            make_private_parents(destination/entry['root']/entry['name'])
        receipts = []
        for full, entry in normalized:
            target = destination/full
            # mkdir(parents=True) may create intermediate directories with umask;
            # explicitly create each so every restored directory stays private.
            for parent in reversed(target.parent.parents):
                if parent.is_relative_to(destination) and not parent.exists():
                    parent.mkdir(mode=0o700)
            target.parent.mkdir(mode=0o700, exist_ok=True)
            whole = hashlib.sha256()
            with target.open('xb') as output:
                target.chmod(0o600)
                for segment in entry['segments']:
                    sha, amount = hashlib.sha256(), 0
                    with open_regular(directory/segment['path']) as (stream, info):
                        if info.st_size != decimal(segment['size']):
                            raise BackupError('HOST_SIZE_MISMATCH')
                        while block := stream.read(CHUNK):
                            check_control(control)
                            amount += len(block)
                            if amount > decimal(segment['size']):
                                raise BackupError('HOST_SIZE_MISMATCH')
                            sha.update(block); whole.update(block); output.write(block)
                    if amount != decimal(segment['size']) or sha.hexdigest() != segment['sha256']:
                        raise BackupError('HOST_DIGEST_MISMATCH')
                output.flush(); os.fsync(output.fileno())
            if whole.hexdigest() != entry['sha256']:
                raise BackupError('HOST_DIGEST_MISMATCH')
            readback = hashlib.sha256()
            with target.open('rb') as stream:
                while block := stream.read(CHUNK):
                    check_control(control); readback.update(block)
            if target.stat().st_size != decimal(entry['size']) or readback.hexdigest() != entry['sha256']:
                raise BackupError('HOST_READBACK_MISMATCH')
            receipts.append({'path': full, 'size': entry['size'], 'sha256': entry['sha256']})
        check_control(control)
        for folder, _, _ in os.walk(destination, topdown=False):
            sync_directory(Path(folder))
        return {'schemaVersion': 1, 'status': 'host_files_verified', 'activationEligible': False,
                'files': receipts, 'blockers': ['HOST_CONFIGURATION_REBIND_REQUIRED', 'QUEUE_INSTALLATION_AND_NODE_REVIEW_REQUIRED']}
    except BaseException:
        shutil.rmtree(destination)
        raise
