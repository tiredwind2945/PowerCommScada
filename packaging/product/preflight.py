#!/usr/bin/env python3
"""Read-only host observations for the first-install workflow.

Observations are advisory and do not reserve resources: the installer must still
verify the package and claim its paths atomically. No database connection is made.
"""
from __future__ import annotations

import ipaddress
import json
import os
from pathlib import Path
import platform
import shutil
import sys
import subprocess


def _listening_ports() -> set[int]:
    """Read Linux TCP listener tables; inability to read either is unknown."""
    ports = set()
    for name in ('/proc/net/tcp', '/proc/net/tcp6'):
        with open(name, encoding='ascii') as stream:
            next(stream)
            for line in stream:
                fields = line.split()
                if len(fields) < 4:
                    raise ValueError('malformed TCP listener table')
                if fields[3] == '0A':
                    ports.add(int(fields[1].rsplit(':', 1)[1], 16))
    return ports


def collect_preflight(plan: dict, *, ports: dict[str, int] | None = None,
                      required_commands: tuple[str, ...] = ('openssl',),
                      package_platform: dict | None = None) -> dict:
    """Observe a validated scenario_plan without creating files or opening ports.

    ``package_platform`` may come from a verified package manifest. Its machine
    is compared exactly, whereas libc versions are observations, not ABI proof.
    ``ready`` only covers definite errors in this report; warnings remain unverified.
    """
    checks = []
    def add(name, status, detail):
        checks.append({'name': name, 'status': status, 'detail': detail})

    system, machine = platform.system(), platform.machine()
    add('system', 'ok' if system == 'Linux' else 'error', system or 'unknown')
    version = '.'.join(map(str, sys.version_info[:3]))
    add('python', 'ok' if sys.version_info >= (3, 10) else 'error', version)
    add('architecture', 'info', machine or 'unknown')
    libc_name, libc_version = platform.libc_ver()
    add('libc', 'info' if libc_name and libc_version else 'warning',
        ' '.join(filter(None, (libc_name, libc_version))) or 'unknown; runtime compatibility not established')
    if package_platform:
        expected_system = package_platform.get('system')
        expected_machine = package_platform.get('machine')
        if expected_system and expected_machine:
            matching = expected_system == system and expected_machine == machine
            add('package-platform', 'ok' if matching else 'error',
                'host matches package platform' if matching else 'host and package platform differ')
        else:
            add('package-platform', 'warning', 'package platform metadata incomplete')
    else:
        add('package-platform', 'warning', 'package platform not supplied; compatibility not established')

    commands = list(required_commands)
    if plan.get('mode') == 'systemd' and 'systemctl' not in commands:
        commands.append('systemctl')
    for command in commands:
        if not isinstance(command, str) or not command or '/' in command:
            raise ValueError('Invalid required command')
        found = shutil.which(command)
        add('command:' + command, 'ok' if found else 'error', 'available' if found else 'not found')

    for label, raw in plan['directories'].items():
        path = Path(raw)
        # A symlink or any existing leaf is refused by first-install, even empty.
        if path.exists() or path.is_symlink():
            add('directory:' + label, 'error', 'destination already exists; existing installations are never adopted')
            continue
        ancestor = path.parent
        while not ancestor.exists() and not ancestor.is_symlink() and ancestor != ancestor.parent:
            ancestor = ancestor.parent
        if any(part.is_symlink() for part in [path, *path.parents]):
            add('directory:' + label, 'error', 'a path component is a symbolic link')
        elif not ancestor.is_dir():
            add('directory:' + label, 'error', 'nearest existing parent is not a directory')
        elif not os.access(ancestor, os.W_OK | os.X_OK):
            add('directory:' + label, 'error', 'nearest existing parent is not writable by this user')
        else:
            add('directory:' + label, 'ok', 'new destination; nearest existing parent is writable')
            try:
                free = shutil.disk_usage(ancestor).free
            except OSError:
                add('disk:' + label, 'warning', 'available space could not be inspected')
            else:
                add('disk:' + label, 'info', f'{free} bytes available; capacity requirement not determined')

    ports = ports or {}
    for label, number in ports.items():
        if not isinstance(label, str) or not label or type(number) is not int or not 1 <= number <= 65535:
            raise ValueError('Invalid TCP port')
    if len(set(ports.values())) != len(ports):
        add('ports', 'error', 'requested TCP ports overlap')
    if ports:
        try:
            occupied = _listening_ports()
        except (OSError, ValueError, StopIteration):
            for label in ports:
                add('port:' + label, 'warning', 'listener table unavailable; port not verified')
        else:
            for label, number in ports.items():
                add('port:' + label, 'error' if number in occupied else 'ok',
                    'TCP port is listening' if number in occupied else 'no TCP listener observed; not reserved')
    if 'Scada' in plan.get('components', []):
        add('database', 'warning', 'not inspected; existing data, credentials and migration readiness require separate verification')
    return {'schemaVersion': 1, 'ready': not any(item['status'] == 'error' for item in checks),
            'checks': checks, 'readOnly': True,
            'limitations': ['Observations can change before installation; paths and ports are not reserved.',
                            'Runtime ABI, database state, browser login and business operation are not established.']}


def check_access_host(host: str) -> dict:
    """Observe whether a literal IP is assigned to an enabled local interface.

    Uses iproute2's JSON address listing, with no bind or network requests. DNS
    names are deliberately not resolved and produce a warning. Unknown local
    IP inventory fails closed, before any installation mutation.
    """
    if not isinstance(host, str) or not host or host != host.strip():
        raise ValueError('Invalid access host')
    try:
        address = ipaddress.ip_address(host)
    except ValueError:
        return {'name': 'access-host', 'status': 'warning',
                'detail': 'DNS name is not resolved; external reachability is not verified'}
    executable = shutil.which('ip')
    if not executable:
        return {'name': 'access-host', 'status': 'error',
                'detail': 'iproute2 is unavailable; local IP assignment cannot be verified'}
    try:
        result = subprocess.run([executable, '-j', 'address', 'show'], check=True,
                                stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, timeout=10)
        if len(result.stdout) > 4 * 1024 * 1024:
            raise ValueError('address inventory too large')
        entries = json.loads(result.stdout)
        if not isinstance(entries, list):
            raise ValueError('invalid address inventory')
        found_up = False
        for item in entries:
            if not isinstance(item, dict) or not isinstance(item.get('flags'), list) or not isinstance(item.get('addr_info'), list):
                raise ValueError('invalid address inventory')
            for info in item['addr_info']:
                if not isinstance(info, dict) or not isinstance(info.get('local'), str):
                    raise ValueError('invalid address inventory')
                try:
                    local = ipaddress.ip_address(info['local'])
                except ValueError as exc:
                    raise ValueError('invalid address inventory') from exc
                if local == address and 'UP' in item['flags']:
                    found_up = True
        if found_up:
            return {'name': 'access-host', 'status': 'ok',
                    'detail': 'IP is assigned to an enabled local interface; external reachability not verified'}
        return {'name': 'access-host', 'status': 'error',
                'detail': 'IP is not assigned to an enabled local interface'}
    except (OSError, subprocess.SubprocessError, UnicodeError, ValueError, TypeError):
        return {'name': 'access-host', 'status': 'error',
                'detail': 'local IP inventory is unavailable or invalid'}
