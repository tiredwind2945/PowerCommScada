#!/usr/bin/env python3
"""Verify, install and transactionally upgrade trusted PowerComm Linux packages."""
from __future__ import annotations

import argparse
import contextlib
import fcntl
import hashlib
import json
import os
from pathlib import Path, PurePosixPath
import re
import shutil
import stat
import subprocess
import sys
import tarfile
import tempfile
import time
from urllib.parse import urlsplit
from urllib.request import HTTPRedirectHandler, ProxyHandler, build_opener
import uuid


SYSTEM_LIBRARIES = frozenset({
    "libc.so.6", "libm.so.6", "libpthread.so.0", "libdl.so.2", "librt.so.1",
    "libresolv.so.2", "libutil.so.1", "ld-linux-x86-64.so.2", "ld-linux-aarch64.so.1",
})
REQUIRED_FILES = {
    "bin/powercomm-forwarderd", "bin/powercomm-runtime-probe", "bin/powercomm-launch",
    "web/index.html", "plugins/tls/libqopensslbackend.so", "plugins/sqldrivers/libqsqlite.so",
    "share/powercomm/packaging/powercomm-forwarder.service",
}
MARKER = "powercomm-forwarder-installation-v1\n"


def safe_relative(name: str) -> PurePosixPath:
    path = PurePosixPath(name)
    if not name or path.is_absolute() or any(part in {".", ".."} for part in name.split("/")) or "\\" in name:
        raise ValueError(f"Unsafe package path: {name}")
    return path


def plain_tree(root: Path) -> list[Path]:
    paths = [root, *root.rglob("*")]
    for path in paths:
        mode = path.lstat().st_mode
        if not (stat.S_ISREG(mode) or stat.S_ISDIR(mode)):
            raise ValueError(f"Only regular files and directories are allowed: {path}")
    return paths


def verify_package(root: Path, *, check_runtime: bool = True) -> dict:
    root = root.absolute()
    plain_tree(root)
    manifest = json.loads((root / "manifest.json").read_text())
    if manifest.get("schemaVersion") != 1 or manifest.get("product") != "PowerCommForwarder":
        raise ValueError("Unsupported package manifest")
    if not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9._-]{0,127}", manifest.get("packageId", "")):
        raise ValueError("Invalid package ID")
    files = manifest.get("files", {})
    if not isinstance(files, dict) or not REQUIRED_FILES.issubset(files):
        raise ValueError("Package is missing required daemon, Web or runtime files")
    for name, metadata in files.items():
        path = root / safe_relative(name)
        if not path.is_file() or path.stat().st_size != metadata["size"]:
            raise ValueError(f"Missing or wrong-size package file: {name}")
        if hashlib.sha256(path.read_bytes()).hexdigest() != metadata["sha256"]:
            raise ValueError(f"Package checksum mismatch: {name}")
        if bool(path.stat().st_mode & 0o111) != metadata.get("executable", False):
            raise ValueError(f"Package executable mode mismatch: {name}")
    actual = {path.relative_to(root).as_posix() for path in root.rglob("*") if path.is_file()}
    if actual != set(files) | {"manifest.json"}:
        raise ValueError("Package contains files not covered by its manifest")
    if check_runtime:
        env = {"PATH": "/usr/bin:/bin", "LANG": "C.UTF-8", "LD_LIBRARY_PATH": str(root / "lib"),
               "QT_PLUGIN_PATH": str(root / "plugins")}
        binaries = [root / "bin/powercomm-forwarderd", root / "bin/powercomm-runtime-probe",
                    *(root / "plugins").rglob("*.so"), *(root / "lib").glob("*.so*")]
        for binary in binaries:
            if binary.read_bytes()[:4] != b"\x7fELF":
                raise ValueError(f"Expected an ELF binary: {binary}")
            output = subprocess.check_output(["ldd", str(binary)], env=env, text=True, stderr=subprocess.STDOUT)
            if "not found" in output:
                raise ValueError(f"Unresolved runtime dependency: {binary}\n{output}")
            for line in output.splitlines():
                match = re.match(r"\s*(\S+)\s+=>\s+(/\S+)", line)
                if match and match[1] not in SYSTEM_LIBRARIES and not Path(match[2]).resolve().is_relative_to(root.resolve()):
                    raise ValueError(f"Runtime dependency escaped the package: {line.strip()}")
        subprocess.run([str(root / "bin/powercomm-launch"), "--version"], env=env, check=True,
                       stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=10)
        subprocess.run([str(root / "bin/powercomm-runtime-probe")], env=env, check=True,
                       stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=10)
    return manifest


def extract_package(package: Path, destination: Path) -> None:
    if package.is_dir():
        plain_tree(package)
        shutil.copytree(package, destination, dirs_exist_ok=True)
        return
    with tarfile.open(package, "r:gz") as archive:
        members = archive.getmembers()
        if len(members) > 10000 or sum(item.size for item in members) > 1024 * 1024 * 1024:
            raise ValueError("Package exceeds extraction limits")
        seen: set[str] = set()
        for item in members:
            relative = safe_relative(item.name)
            if item.name in seen or not (item.isfile() or item.isdir()) or item.size > 256 * 1024 * 1024:
                raise ValueError(f"Unsafe archive entry: {item.name}")
            seen.add(item.name)
            target = destination / relative
            if item.isdir():
                target.mkdir(parents=True, exist_ok=True)
            else:
                target.parent.mkdir(parents=True, exist_ok=True)
                stream = archive.extractfile(item)
                if stream is None:
                    raise ValueError(f"Unreadable archive entry: {item.name}")
                with stream, target.open("xb") as output:
                    shutil.copyfileobj(stream, output)
                target.chmod(0o755 if item.mode & 0o111 else 0o644)


def sync_directory(directory: Path) -> None:
    descriptor = os.open(directory, os.O_DIRECTORY)
    try:
        os.fsync(descriptor)
    finally:
        os.close(descriptor)


def atomic_json(path: Path, value: dict) -> None:
    temporary = path.with_name(path.name + "." + uuid.uuid4().hex + ".tmp")
    try:
        with temporary.open("x") as stream:
            stream.write(json.dumps(value, indent=2) + "\n")
            stream.flush()
            os.fsync(stream.fileno())
        temporary.chmod(0o600)
        os.replace(temporary, path)
        sync_directory(path.parent)
    finally:
        temporary.unlink(missing_ok=True)


def checked_path(path: Path) -> Path:
    path = path.absolute()
    if len(path.parts) < 3 or ".." in path.parts or any(parent.is_symlink() for parent in [path, *path.parents]):
        raise ValueError(f"Refusing unsafe deployment path: {path}")
    return path


@contextlib.contextmanager
def installation_lock(prefix: Path):
    prefix = checked_path(prefix)
    marker = prefix / ".powercomm-installation"
    if prefix.exists() and not marker.exists() and any(prefix.iterdir()):
        raise ValueError("Nonempty deployment prefix does not belong to PowerCommForwarder")
    prefix.mkdir(parents=True, exist_ok=True)
    if not marker.exists():
        marker.write_text(MARKER)
    if marker.is_symlink() or marker.read_text() != MARKER:
        raise ValueError("Invalid installation marker")
    lock = prefix / ".deploy.lock"
    descriptor = os.open(lock, os.O_WRONLY | os.O_CREAT | os.O_NOFOLLOW, 0o600)
    with os.fdopen(descriptor, "w") as stream:
        fcntl.flock(stream, fcntl.LOCK_EX | fcntl.LOCK_NB)
        for name in ("releases", "backups"):
            path = prefix / name
            if path.is_symlink():
                raise ValueError(f"Deployment directory may not be a symlink: {path}")
            path.mkdir(exist_ok=True, mode=0o700 if name == "backups" else 0o755)
        yield


def current_release(prefix: Path) -> Path | None:
    current = prefix / "current"
    if not current.is_symlink():
        if current.exists():
            raise ValueError("Current release pointer must be a symlink")
        return None
    target = current.resolve(strict=True)
    if target.parent != (prefix / "releases").resolve():
        raise ValueError("Current release pointer escaped the releases directory")
    return target


def switch_current(prefix: Path, release: Path) -> None:
    if release.parent != prefix / "releases" or release.is_symlink() or not release.is_dir():
        raise ValueError("Invalid release directory")
    temporary = prefix / (".current-" + uuid.uuid4().hex)
    temporary.symlink_to(Path("releases") / release.name)
    try:
        os.replace(temporary, prefix / "current")
        sync_directory(prefix)
    finally:
        temporary.unlink(missing_ok=True)


def stage_release(package: Path, prefix: Path, verifier=verify_package) -> Path:
    with tempfile.TemporaryDirectory(prefix=".stage-", dir=prefix / "releases") as temporary:
        stage = Path(temporary) / "package"
        stage.mkdir()
        extract_package(package, stage)
        manifest = verifier(stage)
        release = prefix / "releases" / manifest["packageId"]
        if release.exists():
            verifier(release)
            if (release / "manifest.json").read_bytes() != (stage / "manifest.json").read_bytes():
                raise ValueError("Package ID already exists with different contents")
        else:
            os.replace(stage, release)
            sync_directory(release.parent)
        return release


def copy_data(source: Path, destination: Path) -> None:
    paths = plain_tree(source)
    shutil.copytree(source, destination, copy_function=shutil.copy2)
    if os.geteuid() == 0:
        for path in paths:
            copied = destination / path.relative_to(source)
            metadata = path.stat()
            os.chown(copied, metadata.st_uid, metadata.st_gid)
    for path in destination.rglob("*"):
        if path.is_file():
            with path.open("rb") as stream:
                os.fsync(stream.fileno())
    for path in reversed(plain_tree(destination)):
        if path.is_dir():
            sync_directory(path)


def data_digest(directory: Path) -> dict:
    return {path.relative_to(directory).as_posix(): hashlib.sha256(path.read_bytes()).hexdigest()
            for path in plain_tree(directory) if path.is_file()}


def backup_data(prefix: Path, data: Path, transaction: dict) -> Path:
    backup = prefix / "backups" / transaction["id"]
    backup.mkdir(mode=0o700)
    if data.exists():
        copy_data(data, backup / "data")
    transaction["dataExisted"] = data.exists()
    metadata = dict(transaction)
    metadata["dataFiles"] = data_digest(backup / "data") if transaction["dataExisted"] else {}
    atomic_json(backup / "metadata.json", metadata)
    sync_directory(backup)
    return backup


def restore_data(prefix: Path, data: Path, transaction: dict) -> None:
    backup = prefix / "backups" / transaction["id"]
    metadata = json.loads((backup / "metadata.json").read_text())
    if metadata["id"] != transaction["id"] or metadata["dataDir"] != str(data):
        raise ValueError("Backup identity does not match this deployment")
    data.parent.mkdir(parents=True, exist_ok=True)
    temporary = data.parent / (".powercomm-restore-" + uuid.uuid4().hex)
    if metadata["dataExisted"]:
        if data_digest(backup / "data") != metadata["dataFiles"]:
            raise ValueError("Backup contents failed checksum verification")
        copy_data(backup / "data", temporary)
    if data.exists():
        plain_tree(data)
        displaced = data.parent / (".powercomm-displaced-" + uuid.uuid4().hex)
        os.replace(data, displaced)
        transaction["displacedData"] = str(displaced)
    if metadata["dataExisted"]:
        os.replace(temporary, data)
    sync_directory(data.parent)


class SystemdController:
    def __init__(self, service: str = "powercomm-forwarder.service"):
        if not re.fullmatch(r"[A-Za-z0-9_.@-]+\.service", service):
            raise ValueError("Invalid systemd service name")
        self.service = service

    def stop(self):
        subprocess.run(["systemctl", "stop", self.service], check=True, timeout=35)

    def start(self):
        subprocess.run(["systemctl", "start", self.service], check=True, timeout=35)


    def wait_ready(self, timeout: float = 20):
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            output = subprocess.check_output([
                "systemctl", "show", self.service,
                "--property=Type,ActiveState,SubState,Result,MainPID"], text=True, timeout=5)
            state = dict(line.split("=", 1) for line in output.splitlines() if "=" in line)
            if state.get("Type") != "notify":
                raise ValueError("systemd readiness requires a Type=notify service")
            if (state.get("ActiveState") == "active" and state.get("SubState") == "running"
                    and state.get("Result") == "success" and int(state.get("MainPID", "0")) > 0):
                return
            if state.get("ActiveState") == "failed":
                raise RuntimeError("Managed service failed before readiness")
            time.sleep(0.2)
        raise RuntimeError("Managed service readiness check failed")


class NoRedirect(HTTPRedirectHandler):
    def redirect_request(self, *args, **kwargs):
        return None


def wait_ready(url: str, timeout: float = 20) -> None:
    parsed = urlsplit(url)
    if parsed.scheme != "http" or parsed.hostname not in {"127.0.0.1", "::1"} or parsed.username or parsed.password:
        raise ValueError("Health URL must use loopback HTTP")
    opener = build_opener(ProxyHandler({}), NoRedirect())
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        try:
            with opener.open(url, timeout=1) as response:
                if response.status == 200:
                    return
        except OSError:
            pass
        time.sleep(0.2)
    raise RuntimeError("Service readiness check failed")


def restore_previous(prefix: Path, data: Path, transaction: dict, controller, health, verifier) -> None:
    previous = prefix / "releases" / transaction["from"]
    verifier(previous)
    controller.stop()
    if transaction.get("dataBackedUp"):
        restore_data(prefix, data, transaction)
    switch_current(prefix, previous)
    controller.start()
    health()


def deploy(action: str, prefix: Path, data: Path, package: Path | None = None,
           controller=None, health=lambda: None, verifier=verify_package) -> dict:
    prefix, data = checked_path(prefix), checked_path(data)
    if prefix.is_relative_to(data) or data.is_relative_to(prefix):
        raise ValueError("Data and installation directories must be separate")
    with installation_lock(prefix):
        pending = prefix / "pending-upgrade.json"
        if action == "recover":
            transaction = json.loads(pending.read_text())
            if transaction["dataDir"] != str(data):
                raise ValueError("Recovery data directory mismatch")
            restore_previous(prefix, data, transaction, controller, health, verifier)
            atomic_json(prefix / "last-recovery.json", transaction)
            pending.unlink()
            sync_directory(prefix)
            return transaction
        if pending.exists():
            raise ValueError("An interrupted upgrade requires recover before another operation")
        current = current_release(prefix)
        if action == "install":
            if current:
                raise ValueError("Already installed; use upgrade")
            release = stage_release(package, prefix, verifier)
            switch_current(prefix, release)
            return {"installed": release.name, "serviceStarted": False}
        if not current or controller is None:
            raise ValueError("Upgrade and rollback require an existing installation and service control")
        verifier(current)
        if action == "rollback":
            transaction = json.loads((prefix / "last-upgrade.json").read_text())
            if transaction["to"] != current.name or transaction["dataDir"] != str(data):
                raise ValueError("Rollback does not match the active installation")
            atomic_json(pending, transaction)
            restore_previous(prefix, data, transaction, controller, health, verifier)
            atomic_json(prefix / "last-rollback.json", transaction)
            pending.unlink()
            sync_directory(prefix)
            return transaction
        release = stage_release(package, prefix, verifier)
        if release == current:
            raise ValueError("Requested package is already active")
        transaction = {"id": uuid.uuid4().hex, "from": current.name, "to": release.name,
                       "dataDir": str(data), "dataBackedUp": False}
        atomic_json(pending, transaction)
        try:
            controller.stop()
            backup_data(prefix, data, transaction)
            transaction["dataBackedUp"] = True
            atomic_json(pending, transaction)
            switch_current(prefix, release)
            controller.start()
            health()
        except Exception:
            restore_previous(prefix, data, transaction, controller, health, verifier)
            atomic_json(prefix / "last-failed-upgrade.json", transaction)
            pending.unlink()
            sync_directory(prefix)
            raise
        atomic_json(prefix / "last-upgrade.json", transaction)
        pending.unlink()
        sync_directory(prefix)
        return transaction


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices=["verify", "install", "upgrade", "rollback", "recover"])
    parser.add_argument("--package", type=Path)
    parser.add_argument("--prefix", type=Path, default=Path("/opt/powercomm"))
    parser.add_argument("--data-dir", type=Path, default=Path("/var/lib/powercomm"))
    parser.add_argument("--manage-service", action="store_true", help="Explicitly allow systemd stop/start")
    parser.add_argument("--service", default="powercomm-forwarder.service")
    parser.add_argument("--readiness", choices=["http", "systemd"], default="http",
                        help="Use systemd READY for managed mode without an HTTP endpoint")
    parser.add_argument("--ready-url", default="http://127.0.0.1:8080/api/v1/health/ready")
    args = parser.parse_args()
    if args.action in {"verify", "install", "upgrade"} and args.package is None:
        parser.error("--package is required")
    if args.action in {"upgrade", "rollback", "recover"} and not args.manage_service:
        parser.error("--manage-service is required because data backup and rollback require a stopped service")
    if args.action == "verify":
        with tempfile.TemporaryDirectory(prefix="powercomm-verify-") as temporary:
            extract_package(args.package, Path(temporary))
            result = verify_package(Path(temporary))
            print(json.dumps({"verified": result["packageId"], "releaseEligible": result.get("releaseEligible", False)}))
    else:
        controller = SystemdController(args.service) if args.manage_service else None
        health = (controller.wait_ready if args.readiness == "systemd" and controller
                  else lambda: wait_ready(args.ready_url))
        result = deploy(args.action, args.prefix, args.data_dir, args.package, controller, health)
        print(json.dumps(result, indent=2))
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (OSError, ValueError, KeyError, RuntimeError, subprocess.SubprocessError, tarfile.TarError) as error:
        print(f"Deployment failed: {error}", file=sys.stderr)
        sys.exit(1)
