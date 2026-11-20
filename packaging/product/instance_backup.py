"""Bounded, ordinary ZIP64 instance artifacts. No live restore or service control.

This module intentionally cannot promote a database snapshot to a complete host
backup: that requires a maintenance boundary from the deployment coordinator.
Only trusted local code supplies source paths; uploaded names never become paths
outside a newly claimed private staging directory.
"""
from __future__ import annotations

from contextlib import contextmanager
from dataclasses import dataclass
import hashlib
import json
import os
from pathlib import Path
import re
import stat
import struct
import tempfile
import zipfile

FORMAT = "powercommscada.instance-backup"
CHUNK = 1024 * 1024
KINDS = {"records", "resource", "credential", "metadata", "sqlite"}
PREFIXES = {"records": "records/", "resource": "files/", "credential": "credentials/",
            "sqlite": "files/", "metadata": ""}


class BackupError(ValueError):
    """Stable diagnostic code; never includes credentials or source paths."""


@dataclass(frozen=True)
class Limits:
    total: int = 10 * 1024**3
    entry: int = 1024**3
    manifest: int = 1024**2
    entries: int = 10000
    archive: int = 11 * 1024**3

    def check(self):
        if any(type(n) is not int or n < 1 for n in
               (self.total, self.entry, self.manifest, self.entries, self.archive)):
            raise BackupError("BACKUP_LIMIT_INVALID")
        if self.entries > 10000 or self.manifest > 1024**2:
            raise BackupError("BACKUP_METADATA_LIMIT_INVALID")


@dataclass(frozen=True)
class Source:
    path: Path
    name: str
    kind: str


def check_control(control):
    # A missing callback is not authorization. CLI callers explicitly provide a
    # local-operation check; a future HTTP adapter must check current grants.
    if control is None or control() is not True:
        raise BackupError("BACKUP_CANCELLED_OR_UNAUTHORIZED")


def safe_name(name):
    if (not isinstance(name, str) or len(name) > 512
            or not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9._/-]*", name)
            or any(part in {"", ".", ".."} for part in name.split("/"))):
        raise BackupError("BACKUP_PATH_INVALID")
    return name


def fields(value, required):
    if not isinstance(value, dict) or set(value) != set(required):
        raise BackupError("BACKUP_FIELDS_INVALID")


def _unique(pairs):
    result = {}
    for key, value in pairs:
        if key in result:
            raise BackupError("BACKUP_JSON_DUPLICATE_KEY")
        result[key] = value
    return result


def decode(data):
    try:
        return json.loads(data, object_pairs_hook=_unique,
                          parse_constant=lambda _: (_ for _ in ()).throw(BackupError("BACKUP_JSON_INVALID")))
    except (ValueError, UnicodeError, RecursionError) as exc:
        if isinstance(exc, BackupError):
            raise
        raise BackupError("BACKUP_JSON_INVALID") from None


def encode(value):
    return json.dumps(value, ensure_ascii=True, sort_keys=True, separators=(",", ":"), allow_nan=False).encode()


def decimal(value):
    if not isinstance(value, str) or not re.fullmatch(r"0|[1-9][0-9]{0,19}", value):
        raise BackupError("BACKUP_SIZE_INVALID")
    return int(value)


@contextmanager
def open_regular(path):
    """Walk every component without following links; refuse pipes before read."""
    path = Path(path)
    if not path.is_absolute() or ".." in path.parts:
        raise BackupError("BACKUP_SOURCE_PATH_INVALID")
    directory = os.open("/", os.O_RDONLY | os.O_DIRECTORY)
    try:
        for component in path.parts[1:-1]:
            following = os.open(component, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW, dir_fd=directory)
            os.close(directory)
            directory = following
        descriptor = os.open(path.name, os.O_RDONLY | os.O_NOFOLLOW | os.O_NONBLOCK, dir_fd=directory)
        try:
            info = os.fstat(descriptor)
            if not stat.S_ISREG(info.st_mode):
                raise BackupError("BACKUP_SOURCE_TYPE_INVALID")
            with os.fdopen(descriptor, "rb", closefd=False) as stream:
                yield stream, info
        finally:
            os.close(descriptor)
    except OSError:
        raise BackupError("BACKUP_SOURCE_UNAVAILABLE") from None
    finally:
        os.close(directory)


def private_directory(path):
    path = Path(path)
    if not path.is_absolute() or ".." in path.parts:
        raise BackupError("BACKUP_DIRECTORY_INVALID")
    if any(p.is_symlink() for p in (path, *path.parents)):
        raise BackupError("BACKUP_DIRECTORY_INVALID")
    info = path.stat()
    if not stat.S_ISDIR(info.st_mode) or info.st_mode & 0o077 or info.st_uid != os.geteuid():
        raise BackupError("BACKUP_DIRECTORY_INVALID")
    return path


def sync_directory(path):
    fd = os.open(path, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW)
    try:
        os.fsync(fd)
    finally:
        os.close(fd)


def _metadata(value):
    fields(value, ("business", "database", "sourceSchemaVersion", "producerVersion",
                   "sourceInstanceId", "snapshotTimeUtc", "coverage"))
    if value["business"] not in {"forward", "auxiliary", "central"} or value["database"] not in {"mysql", "sqlite"}:
        raise BackupError("BACKUP_PROFILE_INVALID")
    if type(value["sourceSchemaVersion"]) is not int or value["sourceSchemaVersion"] < 1:
        raise BackupError("BACKUP_VERSION_INVALID")
    for key in ("producerVersion", "sourceInstanceId"):
        if not isinstance(value[key], str) or not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9._:-]{0,127}", value[key]):
            raise BackupError("BACKUP_IDENTITY_INVALID")
    from datetime import datetime
    try:
        text = value["snapshotTimeUtc"]
        if not isinstance(text, str) or not text.endswith("Z") or len(text) > 32:
            raise ValueError()
        datetime.fromisoformat(text[:-1] + "+00:00")
    except (ValueError, TypeError):
        raise BackupError("BACKUP_TIME_INVALID") from None
    if value["coverage"] not in {"database_snapshot", "host_instance"}:
        raise BackupError("BACKUP_COVERAGE_INVALID")


def validate_manifest(value, limits):
    fields(value, ("format", "version", "metadata", "entries"))
    if value["format"] != FORMAT or type(value["version"]) is not int or value["version"] != 1:
        raise BackupError("BACKUP_FORMAT_UNSUPPORTED")
    _metadata(value["metadata"])
    if not isinstance(value["entries"], list) or not 1 <= len(value["entries"]) < limits.entries:
        raise BackupError("BACKUP_ENTRY_LIMIT")
    names, total = {}, 0
    for entry in value["entries"]:
        fields(entry, ("path", "size", "sha256", "kind"))
        name = safe_name(entry["path"])
        kind = entry["kind"]
        if name == "manifest.json" or name in names or kind not in KINDS:
            raise BackupError("BACKUP_ENTRY_INVALID")
        if kind == "metadata":
            if name not in {"restore-info.json", "records/catalog.json"}:
                raise BackupError("BACKUP_ENTRY_INVALID")
        elif not name.startswith(PREFIXES[kind]):
            raise BackupError("BACKUP_ENTRY_INVALID")
        if not isinstance(entry["sha256"], str) or not re.fullmatch(r"[0-9a-f]{64}", entry["sha256"]):
            raise BackupError("BACKUP_DIGEST_INVALID")
        size = decimal(entry["size"])
        total += size
        if size > limits.entry or total > limits.total:
            raise BackupError("BACKUP_SIZE_LIMIT")
        names[name] = entry
    if "restore-info.json" not in names or (value["metadata"]["database"] == "mysql" and "records/catalog.json" not in names):
        raise BackupError("BACKUP_REQUIRED_ENTRY_MISSING")
    if value["metadata"]["coverage"] == "host_instance" and "files/host/catalog.json" not in names:
        raise BackupError("BACKUP_HOST_CATALOG_REQUIRED")
    if any(parent in names for name in names for parent in
           (str(p) for p in Path(name).parents if str(p) != ".")):
        raise BackupError("BACKUP_PATH_COLLISION")
    return names


def _directory_budget(stream, limits):
    """Bound the central directory before zipfile allocates member metadata."""
    stream.seek(0, os.SEEK_END)
    size = stream.tell()
    if size < 22 or size > limits.archive:
        raise BackupError("BACKUP_ARCHIVE_SIZE_LIMIT")
    stream.seek(max(0, size - 65557))
    tail = stream.read(65557)
    offset = tail.rfind(b"PK\x05\x06")
    if offset < 0 or len(tail) - offset < 22:
        raise BackupError("BACKUP_ZIP_INVALID")
    _, disk, start_disk, disk_entries, count, central_size, central_offset, comment = struct.unpack_from("<4s4H2IH", tail, offset)
    end_offset = size - len(tail) + offset
    if comment or len(tail) - offset != 22 or disk or start_disk or disk_entries != count:
        raise BackupError("BACKUP_ZIP_INVALID")
    if central_size == 0xffffffff or central_offset == 0xffffffff or count == 0xffff:
        if end_offset < 20:
            raise BackupError("BACKUP_ZIP64_INVALID")
        stream.seek(end_offset - 20)
        locator = stream.read(20)
        signature, disk64, record_offset, disks = struct.unpack("<4sIQI", locator)
        if signature != b"PK\x06\x07" or disk64 or disks != 1 or record_offset + 56 != end_offset - 20:
            raise BackupError("BACKUP_ZIP64_INVALID")
        stream.seek(record_offset)
        record = stream.read(56)
        sig, record_size, made, needed, disk, start_disk, disk_entries, count, central_size, central_offset = struct.unpack("<4sQ2H2I4Q", record)
        if sig != b"PK\x06\x06" or record_size != 44 or disk or start_disk or disk_entries != count:
            raise BackupError("BACKUP_ZIP64_INVALID")
        end_offset = record_offset
    if count > limits.entries or central_size > limits.entries * 1024 or central_offset + central_size != end_offset:
        raise BackupError("BACKUP_DIRECTORY_LIMIT")
    stream.seek(0)
    return count, central_offset


def _local_layout(stream, infos, central_offset):
    # Every byte before the central directory must belong to a declared member.
    # Seekable ZIP64 output uses patched local headers, not data descriptors.
    cursor = 0
    for info in sorted(infos, key=lambda item: item.header_offset):
        if info.header_offset != cursor:
            raise BackupError("BACKUP_UNDECLARED_ZIP_DATA")
        stream.seek(cursor)
        fixed = stream.read(30)
        if len(fixed) != 30:
            raise BackupError("BACKUP_ZIP_INVALID")
        sig, version, flags, method, clock, date, crc, compressed, expanded, name_size, extra_size = struct.unpack("<4s5H3I2H", fixed)
        if (sig != b"PK\x03\x04" or flags & ~0x800 or flags != info.flag_bits
                or method != info.compress_type or crc != info.CRC or name_size > 512 or extra_size > 1024):
            raise BackupError("BACKUP_ZIP_LOCAL_HEADER_INVALID")
        if stream.read(name_size) != info.filename.encode('ascii'):
            raise BackupError("BACKUP_ZIP_LOCAL_HEADER_INVALID")
        extra = stream.read(extra_size)
        position, zip64 = 0, None
        while position < len(extra):
            if len(extra) - position < 4:
                raise BackupError("BACKUP_ZIP_LOCAL_HEADER_INVALID")
            kind, size = struct.unpack_from('<HH', extra, position)
            position += 4
            if size > len(extra) - position:
                raise BackupError("BACKUP_ZIP_LOCAL_HEADER_INVALID")
            if kind == 1:
                if zip64 is not None:
                    raise BackupError("BACKUP_ZIP_LOCAL_HEADER_INVALID")
                zip64 = extra[position:position+size]
            position += size
        if expanded == 0xffffffff or compressed == 0xffffffff:
            values = iter(struct.unpack('<' + 'Q' * (len(zip64 or b'') // 8), zip64 or b''))
            if expanded == 0xffffffff:
                expanded = next(values, -1)
            if compressed == 0xffffffff:
                compressed = next(values, -1)
        if expanded != info.file_size or compressed != info.compress_size:
            raise BackupError("BACKUP_ZIP_LOCAL_HEADER_INVALID")
        cursor += 30 + name_size + extra_size + compressed
        if cursor > central_offset:
            raise BackupError("BACKUP_ZIP_LOCAL_HEADER_INVALID")
    if cursor != central_offset:
        raise BackupError("BACKUP_UNDECLARED_ZIP_DATA")


def _verify(stream, limits, control, destination=None):
    limits.check()
    check_control(control)
    declared_count, central_offset = _directory_budget(stream, limits)
    try:
        with zipfile.ZipFile(stream) as archive:
            infos, names = archive.infolist(), set()
            if len(infos) != declared_count or len(infos) > limits.entries:
                raise BackupError("BACKUP_DIRECTORY_LIMIT")
            expanded = 0
            for info in infos:
                name = safe_name(info.filename)
                mode = info.external_attr >> 16
                if (name in names or info.is_dir() or info.flag_bits & ~0x800
                        or info.compress_type not in {zipfile.ZIP_STORED, zipfile.ZIP_DEFLATED}
                        or stat.S_IFMT(mode) not in {0, stat.S_IFREG}):
                    raise BackupError("BACKUP_ZIP_ENTRY_INVALID")
                names.add(name)
                expanded += info.file_size
                if info.file_size > (limits.manifest if name == "manifest.json" else limits.entry) or expanded > limits.total + limits.manifest:
                    raise BackupError("BACKUP_SIZE_LIMIT")
            _local_layout(stream, infos, central_offset)
            if "manifest.json" not in names:
                raise BackupError("BACKUP_MANIFEST_MISSING")
            manifest = decode(archive.read("manifest.json"))
            entries = validate_manifest(manifest, limits)
            if names != set(entries) | {"manifest.json"}:
                raise BackupError("BACKUP_INVENTORY_MISMATCH")
            for name, entry in entries.items():
                check_control(control)
                if archive.getinfo(name).file_size != decimal(entry["size"]):
                    raise BackupError("BACKUP_SIZE_MISMATCH")
                target = None
                try:
                    if destination is not None:
                        path = destination / name
                        path.parent.mkdir(mode=0o700, parents=True, exist_ok=True)
                        target = os.fdopen(os.open(path, os.O_WRONLY | os.O_CREAT | os.O_EXCL | os.O_NOFOLLOW, 0o600), "wb")
                    digest, count = hashlib.sha256(), 0
                    with archive.open(name) as source:
                        while block := source.read(CHUNK):
                            check_control(control)
                            count += len(block)
                            if count > decimal(entry["size"]):
                                raise BackupError("BACKUP_SIZE_MISMATCH")
                            digest.update(block)
                            if target:
                                target.write(block)
                    if count != decimal(entry["size"]) or digest.hexdigest() != entry["sha256"]:
                        raise BackupError("BACKUP_DIGEST_MISMATCH")
                    if target:
                        target.flush()
                        os.fsync(target.fileno())
                finally:
                    if target:
                        target.close()
            check_control(control)
            return manifest
    except (zipfile.BadZipFile, NotImplementedError, EOFError, struct.error, RuntimeError):
        raise BackupError("BACKUP_ZIP_INVALID") from None


def verify_archive(path, *, limits=Limits(), control=None):
    with open_regular(path) as (stream, before):
        result = _verify(stream, limits, control)
        after = os.fstat(stream.fileno())
        if (before.st_size, before.st_mtime_ns, before.st_ctime_ns) != (after.st_size, after.st_mtime_ns, after.st_ctime_ns):
            raise BackupError("BACKUP_SOURCE_CHANGED")
        return result


def write_archive(path, metadata, sources, *, limits=Limits(), control=None):
    """Write a database snapshot ZIP. Host completeness cannot be self-asserted."""
    limits.check()
    _metadata(metadata)
    if metadata["coverage"] != "database_snapshot":
        raise BackupError("BACKUP_MAINTENANCE_BOUNDARY_REQUIRED")
    return _write_archive(path, metadata, sources, limits=limits, control=control)


def _write_archive(path, metadata, sources, *, limits=Limits(), control=None):
    """Internal writer; host caller must hold a verified deployment boundary."""
    limits.check()
    _metadata(metadata)
    destination = Path(path)
    parent = private_directory(destination.parent)
    if destination.exists() or destination.is_symlink():
        raise BackupError("BACKUP_DESTINATION_EXISTS")
    sources = list(sources)
    if not 1 <= len(sources) < limits.entries:
        raise BackupError("BACKUP_ENTRY_LIMIT")
    entries, names, total = [], set(), 0
    fd, temporary_name = tempfile.mkstemp(prefix=".backup-", dir=parent)
    temporary = Path(temporary_name)
    try:
        with os.fdopen(fd, "w+b") as output:
            with zipfile.ZipFile(output, "w", compression=zipfile.ZIP_DEFLATED, allowZip64=True) as archive:
                for item in sources:
                    check_control(control)
                    name = safe_name(item.name)
                    if name in names or name == "manifest.json":
                        raise BackupError("BACKUP_ENTRY_INVALID")
                    names.add(name)
                    digest, count = hashlib.sha256(), 0
                    with open_regular(item.path) as (source, before):
                        if before.st_size > limits.entry or total + before.st_size > limits.total:
                            raise BackupError("BACKUP_SIZE_LIMIT")
                        info = zipfile.ZipInfo(name)
                        info.compress_type = zipfile.ZIP_DEFLATED
                        info.external_attr = (stat.S_IFREG | 0o600) << 16
                        with archive.open(info, "w", force_zip64=True) as target:
                            while block := source.read(CHUNK):
                                check_control(control)
                                count += len(block)
                                if count > before.st_size:
                                    raise BackupError("BACKUP_SOURCE_CHANGED")
                                digest.update(block)
                                target.write(block)
                        after = os.fstat(source.fileno())
                        if (before.st_size, before.st_mtime_ns, before.st_ctime_ns) != (count, after.st_mtime_ns, after.st_ctime_ns):
                            raise BackupError("BACKUP_SOURCE_CHANGED")
                    total += count
                    entries.append({"path": name, "size": str(count), "sha256": digest.hexdigest(), "kind": item.kind})
                manifest = {"format": FORMAT, "version": 1, "metadata": metadata, "entries": entries}
                validate_manifest(manifest, limits)
                content = encode(manifest)
                if len(content) > limits.manifest:
                    raise BackupError("BACKUP_MANIFEST_LIMIT")
                archive.writestr("manifest.json", content)
            output.flush()
            os.fsync(output.fileno())
        verify_archive(temporary, limits=limits, control=control)
        check_control(control)
        os.link(temporary, destination, follow_symlinks=False)
        sync_directory(parent)
        return manifest
    finally:
        temporary.unlink(missing_ok=True)


@contextmanager
def stage_archive(path, staging_parent, *, limits=Limits(), control=None):
    """Snapshot input, verify fully, then extract privately. Never touches live data.

    The yielded directory is temporary and removed on exit, including failures.
    Only after two complete verification passes does a consumer see any files.
    """
    parent = private_directory(staging_parent)
    with tempfile.TemporaryDirectory(prefix=".restore-", dir=parent) as temporary:
        root = Path(temporary)
        snapshot = root / "input.zip"
        with open_regular(path) as (source, before):
            if before.st_size > limits.archive:
                raise BackupError("BACKUP_ARCHIVE_SIZE_LIMIT")
            with os.fdopen(os.open(snapshot, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600), "wb") as target:
                count = 0
                while block := source.read(CHUNK):
                    check_control(control)
                    count += len(block)
                    if count > limits.archive:
                        raise BackupError("BACKUP_ARCHIVE_SIZE_LIMIT")
                    target.write(block)
                target.flush()
                os.fsync(target.fileno())
        manifest = verify_archive(snapshot, limits=limits, control=control)
        destination = root / "contents"
        destination.mkdir(mode=0o700)
        with snapshot.open("rb") as stream:
            _verify(stream, limits, control, destination)
        yield manifest, destination


def run_native(command, *, timeout, control, environment=None):
    """Recheck authority while a long native operation owns a private candidate."""
    import subprocess
    import time
    check_control(control)
    process = subprocess.Popen(command, stdout=subprocess.PIPE, stderr=subprocess.PIPE, env=environment)
    deadline = time.monotonic() + timeout
    try:
        while True:
            check_control(control)
            if time.monotonic() >= deadline:
                raise BackupError("BACKUP_NATIVE_TIMEOUT")
            try:
                stdout, stderr = process.communicate(timeout=0.25)
                break
            except subprocess.TimeoutExpired:
                continue
        check_control(control)
        if len(stdout) > 1024**2 or len(stderr) > 1024**2:
            raise BackupError("BACKUP_NATIVE_OUTPUT_LIMIT")
        return subprocess.CompletedProcess(command, process.returncode, stdout, stderr)
    finally:
        if process.poll() is None:
            process.terminate()
            try:
                process.wait(timeout=5)
            except subprocess.TimeoutExpired:
                process.kill()
                process.wait(timeout=5)
        if process.stdout:
            process.stdout.close()
        if process.stderr:
            process.stderr.close()


def export_database_snapshot(capture_tool, output, *, business, host, port, database,
                             username, password_env, instance_id, identity_domain,
                             producer_version, control):
    """Local CLI adapter to the native consistent snapshot repository."""
    import subprocess
    parent = private_directory(Path(output).parent)
    with tempfile.TemporaryDirectory(prefix=".records-", dir=parent) as temporary:
        root = Path(temporary)
        records = root / "records"
        storage = root / "mysql-storage"
        command = [str(capture_tool), "export-records", "--output", str(records),
                   "--storage-output", str(storage),
                   "--host", host, "--port", str(port), "--database", database,
                   "--username", username, "--password-env", password_env,
                   "--source-deployment", instance_id, "--source-identity-domain", identity_domain]
        check_control(control)
        completed = run_native(command, timeout=360, control=control)
        if completed.returncode:
            match = re.search(rb"(?:^|\n)Package capture failed: ([A-Z][A-Z0-9_]{1,127})\s*$", completed.stderr)
            raise BackupError(match[1].decode('ascii') if match else "BACKUP_NATIVE_CAPTURE_FAILED_EXIT_" + str(completed.returncode))
        catalog = decode((records / "catalog.json").read_bytes())
        metadata = {"business": business, "database": "mysql", "sourceSchemaVersion": catalog["sourceSchemaVersion"],
                    "producerVersion": producer_version, "sourceInstanceId": instance_id,
                    "snapshotTimeUtc": catalog["snapshot"]["boundaryUtc"], "coverage": "database_snapshot"}
        restore_info = root / "restore-info.json"
        restore_info.write_bytes(encode({"schemaVersion": 1, "coverage": "database_snapshot",
            "externalSecretRefs": catalog["snapshot"]["externalSecretRefs"],
            "liveDataInstalled": False, "activationEligible": False,
            "blockers": ["HOST_MAINTENANCE_BOUNDARY_REQUIRED", "HOST_FILES_AND_CREDENTIALS_REQUIRED", "DEPLOYMENT_SWITCH_REQUIRED"]}))
        restore_info.chmod(0o600)
        sources = [Source(restore_info, "restore-info.json", "metadata"),
                   Source(records / "catalog.json", "records/catalog.json", "metadata")]
        for participant in catalog["participants"]:
            for name in participant["segments"]:
                safe_name(name)
                sources.append(Source(records / name, "records/" + name, "records"))
        for path in sorted(storage.iterdir()):
            sources.append(Source(path, "files/mysql-storage/" + safe_name(path.name), "resource"))
        return write_archive(output, metadata, sources, control=control)


def install_database_candidate(capture_tool, path, staging_parent, *, host, port,
                               database, username, password_env, target_business, control, request_id):
    """Install only a newly created isolated database; no runtime switch/start.

    Connection and provisioner credentials are supplied by the trusted target
    deployment, never by the uploaded artifact. Native code chooses the new name.
    """
    import subprocess
    if not isinstance(request_id, str) or not re.fullmatch(r'[A-Za-z0-9][A-Za-z0-9_-]{0,127}', request_id):
        raise BackupError("RECOVERY_REQUEST_ID_INVALID")
    receipt_path = private_directory(staging_parent) / ("installation-" + request_id + ".json")
    if receipt_path.exists() or receipt_path.is_symlink():
        raise BackupError("RECOVERY_ORIGINAL_INSTALLATION_REQUIRES_QUERY")
    with stage_archive(path, staging_parent, control=control) as (manifest, directory):
        metadata = manifest["metadata"]
        if metadata["database"] != "mysql":
            raise BackupError("BACKUP_DATABASE_UNSUPPORTED")
        if target_business not in {None, "unconfigured", metadata["business"]}:
            raise BackupError("RECOVERY_BUSINESS_MISMATCH")
        catalog = decode((directory / "records/catalog.json").read_bytes())
        if (catalog["sourceSchemaVersion"] != metadata["sourceSchemaVersion"]
                or catalog["snapshot"]["sourceDeploymentId"] != metadata["sourceInstanceId"]
                or catalog["snapshot"]["boundaryUtc"] != metadata["snapshotTimeUtc"]):
            raise BackupError("BACKUP_SOURCE_BINDING_MISMATCH")
        check_control(control)
        result = run_native([str(capture_tool), "install-independent", "--input", str(directory / "records"),
            "--storage-input", str(directory / "files/mysql-storage"), "--host", host, "--port", str(port),
            "--installation-receipt", str(receipt_path),
            "--database", database, "--username", username, "--password-env", password_env],
            timeout=3900, control=control)
        if result.returncode:
            match = re.search(rb"(?:^|\n)Package capture failed: ([A-Z][A-Z0-9_]{1,127})\s*$", result.stderr)
            raise BackupError(match[1].decode('ascii') if match else "RECOVERY_NATIVE_INSTALL_FAILED")
        check_control(control)
        receipt = decode(result.stdout)
        if (receipt.get("status") != "candidate_verified" or receipt.get("liveDataInstalled") is not False
                or receipt.get("activationEligible") is not False
                or not re.fullmatch(r"powercomm_restore_[0-9a-f]{32}", receipt.get("database", ""))):
            raise BackupError("RECOVERY_NATIVE_RECEIPT_INVALID")
        receipt["requestId"] = request_id
        return receipt


def verify_database_snapshot(capture_tool, path, staging_parent, *, control):
    import subprocess
    with stage_archive(path, staging_parent, control=control) as (manifest, directory):
        if manifest["metadata"]["database"] != "mysql":
            raise BackupError("BACKUP_DATABASE_UNSUPPORTED")
        if manifest["metadata"]["coverage"] != "database_snapshot":
            raise BackupError("BACKUP_HOST_VERIFICATION_UNIMPLEMENTED")
        result = run_native([str(capture_tool), "verify-records", "--input", str(directory / "records")],
                            timeout=360, control=control)
        if result.returncode:
            match = re.search(rb"(?:^|\n)Package capture failed: ([A-Z][A-Z0-9_]{1,127})\s*$", result.stderr)
            raise BackupError(match[1].decode('ascii') if match else "BACKUP_NATIVE_VERIFICATION_FAILED_EXIT_" + str(result.returncode))
        catalog = decode((directory / "records/catalog.json").read_bytes())
        if (catalog["sourceSchemaVersion"] != manifest["metadata"]["sourceSchemaVersion"]
                or catalog["snapshot"]["sourceDeploymentId"] != manifest["metadata"]["sourceInstanceId"]
                or catalog["snapshot"]["boundaryUtc"] != manifest["metadata"]["snapshotTimeUtc"]):
            raise BackupError("BACKUP_SOURCE_BINDING_MISMATCH")
        check_control(control)
        return manifest


def read_installation_receipt(directory, request_id, *, control):
    if not isinstance(request_id, str) or not re.fullmatch(r'[A-Za-z0-9][A-Za-z0-9_-]{0,127}', request_id):
        raise BackupError("RECOVERY_REQUEST_ID_INVALID")
    check_control(control)
    path = private_directory(directory) / ("installation-" + request_id + ".json")
    with open_regular(path) as (stream, info):
        if info.st_size > 65536 or info.st_mode & 0o077 or info.st_uid != os.geteuid():
            raise BackupError("RECOVERY_NATIVE_RECEIPT_INVALID")
        value = decode(stream.read(65537))
    if (not isinstance(value, dict) or value.get("schemaVersion") != 1
            or value.get("phase") not in {"creating", "migrating", "installing", "verifying", "committing", "provisioning_review", "candidate_verified", "failed"}
            or value.get("activationEligible") is not False
            or not re.fullmatch(r'powercomm_restore_[a-f0-9]{32}', value.get("database", ""))):
        raise BackupError("RECOVERY_NATIVE_RECEIPT_INVALID")
    check_control(control)
    return value


def main():
    import argparse
    parser = argparse.ArgumentParser(description="Ordinary ZIP database snapshots and isolated candidate installation; no deployment switch or activation")
    parser.add_argument("operation", choices=("export-database", "verify-database", "install-database", "query-installation"))
    parser.add_argument("--capture-tool", type=Path)
    parser.add_argument("--file", type=Path)
    parser.add_argument("--staging-directory", type=Path)
    parser.add_argument("--business", choices=("forward", "auxiliary", "central", "unconfigured"))
    parser.add_argument("--host", default="127.0.0.1")
    parser.add_argument("--port", type=int, default=3306)
    parser.add_argument("--database")
    parser.add_argument("--username")
    parser.add_argument("--password-env", default="POWERCOMMSCADA_CAPTURE_DB_PASSWORD")
    parser.add_argument("--instance")
    parser.add_argument("--identity-domain")
    parser.add_argument("--producer-version")
    parser.add_argument("--request-id")
    args = parser.parse_args()
    try:
        if args.operation == "query-installation":
            if args.staging_directory is None or args.request_id is None:
                raise BackupError("RECOVERY_QUERY_ARGUMENTS_REQUIRED")
            print(json.dumps(read_installation_receipt(args.staging_directory,
                args.request_id, control=lambda: True)))
            return 0
        if (args.capture_tool is None or args.file is None
                or not args.capture_tool.is_absolute() or not args.file.is_absolute()):
            raise BackupError("BACKUP_LOCAL_PATH_INVALID")
        if args.operation == "install-database":
            if not all((args.business, args.database, args.username, args.request_id)):
                raise BackupError("RECOVERY_INSTALL_ARGUMENTS_REQUIRED")
            receipt = install_database_candidate(args.capture_tool, args.file, args.staging_directory or args.file.parent,
                host=args.host, port=args.port, database=args.database, username=args.username, password_env=args.password_env,
                target_business=args.business, request_id=args.request_id, control=lambda: True)
            print(json.dumps(receipt))
            return 0
        if args.operation == "export-database":
            if not all((args.business, args.database, args.username, args.instance, args.identity_domain, args.producer_version)):
                raise BackupError("BACKUP_EXPORT_ARGUMENTS_REQUIRED")
            if args.business == "unconfigured":
                raise BackupError("BACKUP_PROFILE_INVALID")
            manifest = export_database_snapshot(args.capture_tool, args.file, business=args.business,
                host=args.host, port=args.port, database=args.database, username=args.username,
                password_env=args.password_env, instance_id=args.instance, identity_domain=args.identity_domain,
                producer_version=args.producer_version, control=lambda: True)
        else:
            manifest = verify_database_snapshot(args.capture_tool, args.file,
                args.staging_directory or args.file.parent, control=lambda: True)
        print(json.dumps({"schemaVersion": 1, "status": "verified", "coverage": manifest["metadata"]["coverage"],
                          "entries": len(manifest["entries"]), "liveDataInstalled": False, "activationEligible": False}))
        return 0
    except BackupError as error:
        print(str(error), file=__import__('sys').stderr)
        return 2
    except (OSError, ValueError, __import__('subprocess').SubprocessError):
        print("BACKUP_LOCAL_OPERATION_FAILED", file=__import__('sys').stderr)
        return 2


if __name__ == "__main__":
    raise SystemExit(main())
