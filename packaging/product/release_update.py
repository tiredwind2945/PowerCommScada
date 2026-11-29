"""Replace the program release of an existing deployment."""
from __future__ import annotations

from contextlib import nullcontext
import hashlib
import os
from pathlib import Path
import stat
import subprocess
import tempfile
import time

from package import extract_package, verify_package
import runtime


class UpdateError(RuntimeError):
    """An update outcome that is safe to report to the operator."""


def installation_receipt(record: dict, prefix: Path) -> dict | None:
    if record['schemaVersion'] != 5:
        return None
    path = prefix.parent / 'installation.json'
    receipt = runtime.load_json_object(runtime.private_file(path, secret=True))
    if (receipt.get('schemaVersion') != 1 or receipt.get('phase') != 'ready'
            or receipt.get('root') != str(prefix.parent) or receipt.get('business') != record['scenario']
            or receipt.get('packageId') != record['packageId'] or receipt.get('service') not in {'user', 'process'}):
        raise ValueError("Installation receipt does not match the deployment")
    return receipt


def user_unit(prefix: Path, receipt: dict | None) -> str | None:
    return runtime.user_service_name(prefix.parent) if receipt and receipt['service'] == 'user' else None


def systemctl(unit: str, action: str, *args: str) -> str:
    result = subprocess.run(['systemctl', '--user', action, unit, *args], check=True,
                            capture_output=True, text=True, timeout=195)
    return result.stdout


def service_running(record: dict, unit: str | None) -> bool:
    if unit:
        values = dict(line.split('=', 1) for line in systemctl(
            unit, 'show', '--property=LoadState,ActiveState').splitlines())
        if values.get('LoadState') != 'loaded':
            raise UpdateError("The recorded user service is unavailable")
        if values.get('ActiveState') not in {'active', 'inactive', 'failed'}:
            raise UpdateError("The recorded user service is changing state")
        return values['ActiveState'] == 'active'
    components = runtime.status(record)['components']
    running = {details['processRunning'] for details in components.values()}
    if len(running) != 1:
        raise UpdateError("Recorded services have mixed running states; settle them before updating")
    return running.pop()


def stop_release(record: dict, unit: str | None, directory: Path | None) -> None:
    if unit:
        systemctl(unit, 'stop')
    else:
        runtime.stop(record, locked_directory=directory)


def start_release(record: dict, release: Path, unit: str | None, directory: Path | None) -> None:
    if unit:
        systemctl(unit, 'start')
    else:
        runtime.start(record, release, timeout=60, locked_directory=directory)
        if record['mode'] == 'user':  # The process controller already waited for readiness.
            return
    deadline = time.monotonic() + 60
    while time.monotonic() < deadline:
        if unit:
            ready = runtime.probe_http(record, 'Scada')
            if ready:
                pid = systemctl(unit, 'show', '--property=MainPID', '--value').strip()
                try:
                    ready = pid.isdecimal() and int(pid) > 1 and (
                        Path(f'/proc/{pid}/exe').readlink() == release / 'bin/powercommscada-server')
                except FileNotFoundError:
                    ready = False
        else:
            components = runtime.status(record)['components']
            ready = bool(components) and all(item['processReady'] for item in components.values())
        if ready:
            return
        time.sleep(0.2)
    raise UpdateError("The recorded services did not become ready")


def stage_release(package: Path, prefix: Path, record: dict, installed: dict) -> dict:
    from deploy import select_release

    releases = prefix / 'releases'
    with tempfile.TemporaryDirectory(prefix='.update-', dir=prefix) as temporary:
        temporary = Path(temporary)
        source = temporary / 'source'
        source.mkdir()
        extract_package(package, source)
        manifest = verify_package(source, check_runtime=False, components=record['components'])
        if (set(manifest['components']) != {'Forward', 'Scada'} or 'sourceManifestSha256' in manifest
                or manifest['build']['layoutVersion'] != installed['build']['layoutVersion']):
            raise ValueError("Update requires a complete package matching the installed layout")
        if record['schemaVersion'] == 5 and not {
            'install/bin/install.py', 'share/powercomm/product/managed_mysql.py',
            'share/powercomm/product/installer.py',
        }.issubset(manifest['files']):
            raise ValueError("Update package does not support the installed fixed business")
        digest = hashlib.sha256((source / 'manifest.json').read_bytes()).hexdigest()
        destination = releases / manifest['packageId']
        if destination.exists() or destination.is_symlink():
            existing = verify_package(destination, check_runtime=False)
            if (existing['packageId'] != manifest['packageId']
                    or existing['components'] != record['components']
                    or existing['sourceManifestSha256'] != digest):
                raise ValueError("Package ID is already used by a different release")
        else:
            selected = temporary / 'release'
            select_release(source, selected, manifest, record['components'])
            verify_package(selected, check_runtime=False)
            selected.rename(destination)
            sync_directory(releases)
    return dict(record, packageId=manifest['packageId'], productVersion=manifest['productVersion'],
                sourceManifestSha256=digest)


def sync_directory(path: Path) -> None:
    descriptor = os.open(path, os.O_DIRECTORY)
    try:
        os.fsync(descriptor)
    finally:
        os.close(descriptor)


def switch_release(prefix: Path, record: dict, receipt: dict | None) -> None:
    deployment = prefix / 'deployment.json'
    mode = stat.S_IMODE(deployment.stat().st_mode)
    runtime.atomic_json(deployment, record, mode=mode)
    with tempfile.TemporaryDirectory(prefix='.current-', dir=prefix) as temporary:
        link = Path(temporary) / 'current'
        link.symlink_to(Path('releases') / record['packageId'])
        link.replace(prefix / 'current')
    if receipt:
        runtime.atomic_json(prefix.parent / 'installation.json', dict(receipt, packageId=record['packageId']))
    sync_directory(prefix)


def rollback(prefix: Path, current: dict, journal: dict, directory: Path | None) -> dict:
    previous = journal['previous']
    candidate = journal['candidate']
    receipt = journal['installation']
    if current not in (previous, candidate):
        raise UpdateError("Deployment changed after the recorded update; reconciliation is required")
    unit = user_unit(prefix, receipt)
    stop_release(current, unit, directory)
    switch_release(prefix, previous, receipt)
    record, release, _ = runtime.load_deployment(prefix / 'deployment.json')
    if journal['wasRunning']:
        start_release(record, release, unit, directory)
    (prefix / 'pending-update.json').unlink()
    sync_directory(prefix)
    return {'status': 'rolled_back', 'packageId': record['packageId'], 'running': journal['wasRunning']}


def update(prefix: Path, package: Path | None, expected: dict) -> dict:
    from deploy import checked_directory
    from instance_generation import directory as generation_directory

    prefix = checked_directory(prefix)
    path = prefix / 'deployment.json'
    pending = prefix / 'pending-update.json'
    with runtime.deployment_lock(prefix, updating=True):
        interrupted = pending.exists() or pending.is_symlink()
        if interrupted:
            record = runtime.load_json_object(runtime.private_file(path))
            journal = runtime.load_json_object(runtime.private_file(pending, secret=True))
            if journal.get('schemaVersion') != 1 or record not in (journal['previous'], journal['candidate']):
                raise UpdateError("Interrupted update does not match this deployment")
        else:
            record, _, installed = runtime.load_deployment(path)
        if expected.get('packageId') not in (None, record['packageId']):
            raise UpdateError("Installed package changed; refresh the update input before retrying")
        if any(record[key] != value for key, value in expected.items() if key != 'packageId' and value is not None):
            raise ValueError("Installed scenario, role and service-control mode cannot be changed")
        if not interrupted and package is None:
            raise UpdateError("Specify --package to update an installed deployment")
        with (runtime.runtime_lock(record) if record['mode'] == 'user' else nullcontext()) as directory:
            runtime.assert_maintenance_released(record)
            if interrupted:
                result = rollback(prefix, record, journal, directory)
                if package is not None:
                    raise UpdateError("Interrupted update rolled back; run the update again to use the supplied package")
                return result
            generation = generation_directory(record)
            if record['schemaVersion'] in {2, 3} and (generation.exists() or generation.is_symlink()):
                raise UpdateError("Program update requires the existing deployment without a recovery generation")
            receipt = installation_receipt(record, prefix)
            candidate = stage_release(package, prefix, record, installed)
            if candidate == record:
                return {'status': 'already_current', 'packageId': record['packageId']}
            unit = user_unit(prefix, receipt)
            running = service_running(record, unit)
            journal = {'schemaVersion': 1, 'previous': record, 'candidate': candidate,
                       'installation': receipt, 'wasRunning': running}
            runtime.atomic_json(pending, journal)
            try:
                stop_release(record, unit, directory)
                switch_release(prefix, candidate, receipt)
                if running:
                    start_release(candidate, prefix / 'releases' / candidate['packageId'], unit, directory)
            except (Exception, KeyboardInterrupt):
                try:
                    current = runtime.load_json_object(runtime.private_file(path))
                    rollback(prefix, current, journal, directory)
                except (Exception, KeyboardInterrupt):
                    raise UpdateError("Program update failed and rollback is pending; run update again to reconcile") from None
                raise UpdateError("Program update failed; the previous release was restored") from None
            pending.unlink()
            sync_directory(prefix)
            return {'status': 'updated', 'previousPackageId': record['packageId'],
                    'packageId': candidate['packageId'], 'running': running}
