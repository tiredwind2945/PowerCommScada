"""Offline local storage primitives for instance recovery.

No service is started or stopped here. Deployment-owned callers must supply a
fresh maintenance check before switches. Records never contain SQL passwords.
"""
from __future__ import annotations

from contextlib import contextmanager
import fcntl
import hashlib
import os
from pathlib import Path
import re
import sqlite3
import stat
import tempfile
import time
from urllib.parse import quote

from instance_backup import (BackupError, CHUNK, check_control, decode, encode,
                             fields, open_regular, private_directory, sync_directory)


def snapshot_sqlite(source, destination, *, maximum_bytes=1024**3, timeout=120, control=None, stopped=None):
    """SQLite's backup API includes committed WAL, with cancellation and quotas."""
    destination = Path(destination)
    parent = private_directory(destination.parent)
    if destination.exists() or destination.is_symlink():
        raise BackupError("BACKUP_DESTINATION_EXISTS")
    if type(maximum_bytes) is not int or maximum_bytes <= 0 or not 0 < timeout <= 3600:
        raise BackupError("SQLITE_SNAPSHOT_LIMIT_INVALID")
    deadline = time.monotonic() + timeout
    check_control(control)
    with open_regular(source) as (source_file, original):
        if original.st_size > maximum_bytes:
            raise BackupError("SQLITE_SNAPSHOT_CAPACITY")
        fd, name = tempfile.mkstemp(prefix=".sqlite-", dir=parent)
        os.close(fd)
        temporary = Path(name)
        try:
            uri = "file:" + quote(str(Path(source)), safe="/") + "?mode=ro"
            if stopped is not None:
                check_control(stopped)
                # Opening a closed WAL-mode DB normally creates -wal/-shm.
                # A proved stopped, checkpointed source needs no sidecars. Still
                # use backup(), never copy an active SQLite main file directly.
                if not any(Path(str(source)+suffix).exists() for suffix in ('-wal', '-shm', '-journal')):
                    uri += "&immutable=1"
            with sqlite3.connect(uri, uri=True, timeout=min(timeout, 5)) as reader:
                # The owner holds maintenance exclusion. Also reject replacement
                # between the no-follow inspection and SQLite's own open.
                current = os.stat(source, follow_symlinks=False)
                if (current.st_dev, current.st_ino) != (original.st_dev, original.st_ino):
                    raise BackupError("SQLITE_SOURCE_CHANGED")
                reader.execute("PRAGMA query_only=ON")
                reader.execute("PRAGMA trusted_schema=OFF")
                page_size = reader.execute("PRAGMA page_size").fetchone()[0]
                def progress(status, remaining, total):
                    check_control(control)
                    if stopped is not None:
                        check_control(stopped)
                    if time.monotonic() >= deadline:
                        raise BackupError("SQLITE_SNAPSHOT_TIMEOUT")
                    if total * page_size > maximum_bytes:
                        raise BackupError("SQLITE_SNAPSHOT_CAPACITY")
                writer = sqlite3.connect(temporary)
                try:
                    reader.backup(writer, pages=128, progress=progress, sleep=0.01)
                    writer.execute("PRAGMA trusted_schema=OFF")
                    if writer.execute("PRAGMA quick_check").fetchall() != [("ok",)]:
                        raise BackupError("SQLITE_SNAPSHOT_INTEGRITY")
                    version = writer.execute("PRAGMA user_version").fetchone()[0]
                finally:
                    writer.close()
            # Context manager above commits/rolls back but does not close SQLite.
            reader.close()
            if temporary.stat().st_size > maximum_bytes:
                raise BackupError("SQLITE_SNAPSHOT_CAPACITY")
            digest = hashlib.sha256()
            with temporary.open("rb") as stream:
                while block := stream.read(CHUNK):
                    check_control(control)
                    digest.update(block)
                os.fsync(stream.fileno())
            check_control(control)
            os.link(temporary, destination, follow_symlinks=False)
            sync_directory(parent)
            return {"schemaVersion": 1, "userVersion": version,
                    "bytes": str(destination.stat().st_size), "sha256": digest.hexdigest()}
        except sqlite3.Error:
            raise BackupError("SQLITE_SNAPSHOT_FAILED") from None
        finally:
            if 'reader' in locals():
                reader.close()
            temporary.unlink(missing_ok=True)


def _identifier(value):
    if not isinstance(value, str) or not re.fullmatch(r"[a-zA-Z0-9][a-zA-Z0-9_-]{0,127}", value):
        raise BackupError("RECOVERY_IDENTIFIER_INVALID")
    return value


def validate_descriptor(value):
    fields(value, ("id", "database", "dataDirectory", "business", "instanceId", "identityDomainId", "digest"))
    _identifier(value['id'])
    for key in ('instanceId', 'identityDomainId'):
        if not isinstance(value[key], str) or not re.fullmatch(r'[A-Za-z0-9][A-Za-z0-9_.:-]{0,127}', value[key]):
            raise BackupError('RECOVERY_IDENTIFIER_INVALID')
    fields(value["database"], ("driver", "binding"))
    if value["database"]["driver"] not in {"mysql", "sqlite"}:
        raise BackupError("RECOVERY_DATABASE_UNSUPPORTED")
    _identifier(value["database"]["binding"])
    if value["business"] not in {"unconfigured", "forward", "auxiliary", "central"}:
        raise BackupError("RECOVERY_BUSINESS_INVALID")
    private_directory(Path(value["dataDirectory"]))
    if not isinstance(value["digest"], str) or not re.fullmatch(r"[0-9a-f]{64}", value["digest"]):
        raise BackupError("RECOVERY_DIGEST_INVALID")


class GenerationStore:
    """One atomic descriptor binds DB + files + identity + rollback together.

    This is a deployment-owned store, not an HTTP authorization layer. Never
    construct descriptors from an uploaded manifest. All mutation requires both
    current authorization and a fresh stopped-writers check from the caller.
    """
    def __init__(self, directory):
        self.directory = private_directory(directory)
        self.state_path = self.directory / "current.json"

    @contextmanager
    def _lock(self):
        fd = os.open(self.directory/"generation.lock", os.O_CREAT | os.O_RDWR | os.O_NOFOLLOW, 0o600)
        try:
            info = os.fstat(fd)
            if not stat.S_ISREG(info.st_mode) or info.st_mode & 0o077 or info.st_uid != os.geteuid():
                raise BackupError("RECOVERY_LOCK_INVALID")
            try:
                fcntl.flock(fd, fcntl.LOCK_EX | fcntl.LOCK_NB)
            except BlockingIOError:
                raise BackupError("RECOVERY_BUSY") from None
            yield
        finally:
            os.close(fd)

    def _read(self):
        with open_regular(self.state_path) as (stream, info):
            if info.st_mode & 0o077 or info.st_size > 1024**2 or info.st_uid != os.geteuid():
                raise BackupError("RECOVERY_STATE_INVALID")
            value = decode(stream.read(1024**2 + 1))
        fields(value, ("schemaVersion", "version", "phase", "operationId", "active", "rollback", "candidate"))
        if (value["schemaVersion"] != 1 or type(value["version"]) is not int or value["version"] < 1
                or value["phase"] not in {"active", "staged", "pending_activation", "activating", "ready", "waiting_nodes", "activation_unknown"}):
            raise BackupError("RECOVERY_STATE_INVALID")
        _identifier(value["operationId"])
        validate_descriptor(value["active"])
        for key in ("rollback", "candidate"):
            if value[key] is not None:
                validate_descriptor(value[key])
        if (value["phase"] == "staged") != (value["candidate"] is not None):
            raise BackupError("RECOVERY_STATE_INVALID")
        if value["phase"] in {"pending_activation", "activating", "ready", "waiting_nodes", "activation_unknown"} and value["rollback"] is None:
            raise BackupError("RECOVERY_STATE_INVALID")
        return value

    def _write(self, value):
        fd, name = tempfile.mkstemp(prefix=".generation-", dir=self.directory)
        temporary = Path(name)
        try:
            with os.fdopen(fd, "wb") as stream:
                stream.write(encode(value))
                stream.flush()
                os.fsync(stream.fileno())
            os.replace(temporary, self.state_path)
            sync_directory(self.directory)
        finally:
            temporary.unlink(missing_ok=True)

    def initialize(self, descriptor, *, control, maintenance):
        validate_descriptor(descriptor)
        with self._lock():
            check_control(control)
            check_control(maintenance)
            if self.state_path.exists() or self.state_path.is_symlink():
                raise BackupError("RECOVERY_STATE_EXISTS")
            value = {"schemaVersion": 1, "version": 1, "phase": "active", "operationId": "initial",
                     "active": descriptor, "rollback": None, "candidate": None}
            self._write(value)
            return value

    def read(self, *, control):
        with self._lock():
            check_control(control)
            value = self._read()
            check_control(control)
            return value

    def _mutate(self, expected_version, operation_id, control, maintenance, update):
        _identifier(operation_id)
        with self._lock():
            check_control(control)
            check_control(maintenance)
            value = self._read()
            if type(expected_version) is not int or value["version"] != expected_version:
                raise BackupError("RECOVERY_VERSION_CONFLICT")
            update(value)
            value["version"] += 1
            value["operationId"] = operation_id
            check_control(control)
            check_control(maintenance)
            self._write(value)
            return value

    def stage(self, descriptor, expected_version, operation_id, *, control, maintenance):
        validate_descriptor(descriptor)
        def update(value):
            if value["phase"] != "active" or value["rollback"] is not None:
                raise BackupError("RECOVERY_UNFINISHED_OR_ROLLBACK_RETAINED")
            if (descriptor["id"] == value["active"]["id"]
                    or descriptor["database"]["driver"] != value["active"]["database"]["driver"]
                    or descriptor["database"] == value["active"]["database"]
                    or descriptor["dataDirectory"] == value["active"]["dataDirectory"]
                    or descriptor['business'] == 'unconfigured'
                    or value['active']['business'] not in {'unconfigured', descriptor['business']}):
                raise BackupError("RECOVERY_CANDIDATE_NOT_ISOLATED")
            first, second = Path(descriptor["dataDirectory"]), Path(value["active"]["dataDirectory"])
            if first.is_relative_to(second) or second.is_relative_to(first):
                raise BackupError("RECOVERY_CANDIDATE_NOT_ISOLATED")
            value["candidate"] = descriptor
            value["phase"] = "staged"
        return self._mutate(expected_version, operation_id, control, maintenance, update)

    def switch_verified(self, expected_version, operation_id, verified_digest, *, control, maintenance):
        def update(value):
            if value["operationId"] != operation_id or value["phase"] != "staged" or value["candidate"]["digest"] != verified_digest:
                raise BackupError("RECOVERY_VERIFICATION_REQUIRED")
            value["rollback"], value["active"] = value["active"], value["candidate"]
            value["candidate"] = None
            value["phase"] = "pending_activation"
        return self._mutate(expected_version, operation_id, control, maintenance, update)

    def rollback(self, expected_version, operation_id, *, control, maintenance):
        def update(value):
            if value["phase"] != "pending_activation":
                raise BackupError("RECOVERY_ROLLBACK_FORBIDDEN")
            # Retain the replaced candidate as well; deletion is a separate action.
            value["active"], value["rollback"] = value["rollback"], value["active"]
            value["phase"] = "active"
        return self._mutate(expected_version, operation_id, control, maintenance, update)

    def abandon_staged(self, expected_version, operation_id, *, control, maintenance):
        def update(value):
            if value['phase'] != 'staged' or value['operationId'] != operation_id:
                raise BackupError('RECOVERY_UNCOMMITTED_STAGE_REQUIRED')
            # Preserve the candidate for inspection. The old active descriptor
            # was never switched and remains byte-for-byte the selected storage.
            value['rollback'], value['candidate'] = value['candidate'], None
            value['phase'] = 'active'
        return self._mutate(expected_version, operation_id, control, maintenance, update)

    def claim_activation(self, expected_version, operation_id, *, control, maintenance):
        def update(value):
            if value["phase"] != "pending_activation":
                raise BackupError("RECOVERY_ACTIVATION_ALREADY_CLAIMED")
            value["phase"] = "activating"
        return self._mutate(expected_version, operation_id, control, maintenance, update)

    def record_activation(self, expected_version, operation_id, phase, *, control):
        if phase not in {"ready", "waiting_nodes", "activation_unknown"}:
            raise BackupError("RECOVERY_ACTIVATION_RESULT_INVALID")
        def update(value):
            if value["operationId"] != operation_id or value["phase"] not in {"activating", "activation_unknown", "waiting_nodes"}:
                raise BackupError("RECOVERY_ACTIVATION_RESULT_INVALID")
            value["phase"] = phase
        # Only records the observed result; it cannot start services or switch storage.
        return self._mutate(expected_version, operation_id, control, lambda: True, update)


# Mirrors the adapter's registered v2 schema. The coverage test compares these
# exact statements with LocalForwardConfigStore.cpp and fails on schema drift.
LOCAL_FORWARD_SCHEMA_V2 = (
    "CREATE TABLE metadata (id INTEGER PRIMARY KEY CHECK(id=1), generation INTEGER NOT NULL CHECK(generation>=0), sha256 TEXT NOT NULL)",
    "CREATE TABLE channels (id TEXT PRIMARY KEY NOT NULL, data BLOB NOT NULL)",
    "CREATE TABLE points (id TEXT PRIMARY KEY NOT NULL, channel_id TEXT NOT NULL REFERENCES channels(id), data BLOB NOT NULL)",
    "CREATE TABLE destinations (id TEXT PRIMARY KEY NOT NULL, data BLOB NOT NULL)",
    "CREATE TABLE mappings (id TEXT PRIMARY KEY NOT NULL, point_id TEXT NOT NULL REFERENCES points(id), destination_id TEXT NOT NULL REFERENCES destinations(id), data BLOB NOT NULL)",
    "CREATE TABLE configuration_drafts (ordinal INTEGER PRIMARY KEY AUTOINCREMENT, id TEXT UNIQUE NOT NULL, base_generation INTEGER NOT NULL CHECK(base_generation>=0), sha256 TEXT NOT NULL, data BLOB NOT NULL, state TEXT NOT NULL CHECK(state IN ('draft','publishing','published','failed')), published_generation INTEGER)",
)


# Additive extension. SQLite stores CREATE TABLE without IF NOT EXISTS.
LOCAL_FORWARD_MCP_SCHEMA_V1 = (
    "CREATE TABLE mcp_grant (id INTEGER PRIMARY KEY CHECK(id=1), schema_version INTEGER NOT NULL CHECK(schema_version=1), authz_version INTEGER NOT NULL, enabled INTEGER NOT NULL, actor TEXT NOT NULL)",
    "CREATE TABLE mcp_audit (ordinal INTEGER PRIMARY KEY, time TEXT NOT NULL, action TEXT NOT NULL, actor TEXT NOT NULL, authz_version INTEGER NOT NULL, job_id TEXT UNIQUE, receipt BLOB)",
)


def restore_local_forward_sqlite(source, destination, *, maximum_bytes=1024**3, control=None):
    """Typed independent reconstruction; uploaded SQLite DDL is never executed.

    This verifies storage integrity, schema, references and exact readback. The
    runtime's configuration Codec and pending-activation gate are still required
    before any protocol output. Publication receipts remain historical records.
    """
    import struct
    destination = Path(destination)
    parent = private_directory(destination.parent)
    if destination.exists() or destination.is_symlink():
        raise BackupError('SQLITE_RESTORE_DESTINATION_EXISTS')
    if type(maximum_bytes) is not int or maximum_bytes < 1:
        raise BackupError('SQLITE_RESTORE_LIMIT_INVALID')
    check_control(control)
    fd, name = tempfile.mkstemp(prefix='.sqlite-install-', dir=parent)
    os.close(fd)
    temporary = Path(name)
    reader = writer = None
    total_bytes = total_rows = 0
    def objects(db):
        return db.execute("SELECT type,name,tbl_name,sql FROM sqlite_master ORDER BY type,name").fetchall()
    def quoted(name):
        if not re.fullmatch(r'[a-z][a-z0-9_]{0,63}', name):
            raise BackupError('SQLITE_RESTORE_IDENTIFIER_INVALID')
        return '"' + name + '"'
    def row_digest(row, sha):
        size = 0
        for value in row:
            if value is None:
                tag, payload = b'n', b''
            elif type(value) is int:
                tag, payload = b'i', str(value).encode('ascii')
            elif type(value) is float:
                tag, payload = b'f', struct.pack('>d', value)
            elif isinstance(value, str):
                tag, payload = b't', value.encode('utf-8')
            elif isinstance(value, bytes):
                tag, payload = b'b', value
            else:
                raise BackupError('SQLITE_RESTORE_TYPE_INVALID')
            sha.update(tag + struct.pack('>Q', len(payload)))
            sha.update(payload)
            size += len(payload) + 9
        return size
    try:
        with open_regular(source) as (_, original):
            if original.st_size > maximum_bytes:
                raise BackupError('SQLITE_RESTORE_CAPACITY')
            # Restore consumes the fixed, extracted snapshot, not a live WAL DB.
            if any(Path(str(source)+suffix).exists() for suffix in ('-wal', '-shm', '-journal')):
                raise BackupError('SQLITE_RESTORE_FIXED_SNAPSHOT_REQUIRED')
            uri = 'file:' + quote(str(source), safe='/') + '?mode=ro&immutable=1'
            reader = sqlite3.connect(uri, uri=True)
            reader.execute('PRAGMA trusted_schema=OFF')
            reader.execute('PRAGMA query_only=ON')
            reader.setlimit(sqlite3.SQLITE_LIMIT_LENGTH, min(maximum_bytes, 384*1024**2))
            if reader.execute('PRAGMA user_version').fetchone()[0] != 2:
                raise BackupError('SQLITE_RESTORE_VERSION_UNSUPPORTED')
            writer = sqlite3.connect(temporary)
            writer.execute('PRAGMA trusted_schema=OFF')
            writer.execute('PRAGMA synchronous=FULL')
            actual = objects(reader)
            has_mcp = any(name in {'mcp_grant', 'mcp_audit'} for _, name, _, _ in actual)
            for statement in LOCAL_FORWARD_SCHEMA_V2 + (LOCAL_FORWARD_MCP_SCHEMA_V1 if has_mcp else ()):
                writer.execute(statement)
            writer.execute('PRAGMA user_version=2')
            writer.commit()
            expected = objects(writer)
            if actual != expected:
                raise BackupError('SQLITE_RESTORE_SCHEMA_MISMATCH')
            if reader.execute('PRAGMA quick_check').fetchall() != [('ok',)]:
                raise BackupError('SQLITE_RESTORE_INTEGRITY')
            writer.execute('BEGIN IMMEDIATE')
            receipts = []
            for kind, table, _, _ in expected:
                if kind != 'table':
                    continue
                columns = writer.execute('PRAGMA table_info('+quoted(table)+')').fetchall()
                primary = [column[1] for column in sorted(columns, key=lambda item: item[5]) if column[5]]
                if not primary and table != 'sqlite_sequence':
                    raise BackupError('SQLITE_RESTORE_PRIMARY_KEY_REQUIRED')
                order = primary or ['name']
                select = 'SELECT ' + ','.join(quoted(c[1]) for c in columns) + ' FROM ' + quoted(table) + ' ORDER BY ' + ','.join(quoted(c) for c in order)
                insert = 'INSERT INTO ' + quoted(table) + ' VALUES (' + ','.join('?' for _ in columns) + ')'
                # AUTOINCREMENT inserts populated this trusted internal table.
                if table == 'sqlite_sequence':
                    writer.execute('DELETE FROM sqlite_sequence')
                sha = hashlib.sha256(); count = 0
                for row in reader.execute(select):
                    check_control(control)
                    total_bytes += row_digest(row, sha)
                    total_rows += 1
                    if total_bytes > maximum_bytes or total_rows > 100000000:
                        raise BackupError('SQLITE_RESTORE_CAPACITY')
                    writer.execute(insert, row)
                    count += 1
                readback = hashlib.sha256(); read_count = 0
                for row in writer.execute(select):
                    check_control(control)
                    row_digest(row, readback)
                    read_count += 1
                if read_count != count or readback.digest() != sha.digest():
                    raise BackupError('SQLITE_RESTORE_READBACK_MISMATCH')
                receipts.append({'table': table, 'count': count, 'sha256': sha.hexdigest()})
            if writer.execute('PRAGMA foreign_key_check').fetchone() is not None:
                raise BackupError('SQLITE_RESTORE_FOREIGN_KEY_MISMATCH')
            current = os.stat(source, follow_symlinks=False)
            if (current.st_dev, current.st_ino, current.st_size, current.st_mtime_ns) != (original.st_dev, original.st_ino, original.st_size, original.st_mtime_ns):
                raise BackupError('SQLITE_SOURCE_CHANGED')
            check_control(control)
            if has_mcp:
                # Keep audit evidence. The new instance owner explicitly grants
                # access after candidate restoration and activation.
                grant = writer.execute('SELECT schema_version,authz_version,enabled FROM mcp_grant WHERE id=1').fetchone()
                if grant is None or grant[0] != 1 or type(grant[1]) is not int or not 0 <= grant[1] < 2**63-1 or grant[2] not in (0, 1):
                    raise BackupError('SQLITE_RESTORE_MCP_GRANT_INVALID')
                writer.execute("UPDATE mcp_grant SET authz_version=authz_version+1,enabled=0,actor='' WHERE id=1")
            writer.commit()
            if writer.execute('PRAGMA quick_check').fetchall() != [('ok',)]:
                raise BackupError('SQLITE_RESTORE_INTEGRITY')
            writer.close(); writer = None
            reader.close(); reader = None
            if temporary.stat().st_size > maximum_bytes:
                raise BackupError('SQLITE_RESTORE_CAPACITY')
            with temporary.open('rb') as stream:
                os.fsync(stream.fileno())
            check_control(control)
            os.link(temporary, destination, follow_symlinks=False)
            sync_directory(parent)
            return {'schemaVersion': 1, 'status': 'candidate_verified', 'tables': receipts,
                    'liveDataInstalled': False, 'activationEligible': False}
    except sqlite3.Error:
        raise BackupError('SQLITE_RESTORE_FAILED') from None
    finally:
        if reader:
            reader.close()
        if writer:
            writer.close()
        temporary.unlink(missing_ok=True)
