#!/usr/bin/env python3
"""Zipapp entry: unpack the bounded embedded delivery into a private directory."""
import hashlib
import json
import os
from pathlib import Path
import stat
import sys
import tempfile
import zipfile

FILES = (
    'ONE-CLICK.md', 'installer.py', 'managed_mysql.py', 'database_permissions.py', 'pdf_runtime.py', 'pdf_permissions.py', 'deploy.py', 'package.py',
    'prepare_mysql.py', 'runtime.py', 'instance.py', 'instance_generation.py', 'instance_backup.py',
    'instance_storage.py', 'instance_tasks.py', 'instance_host.py', 'instance_maintenance.py', 'instance_restore.py',
    'templates/powercomm-forwarder.service.in', 'templates/powercomm-scada.service.in',
    'product.tar.gz',
)
MAX_PACKAGE_SIZE = 4 * 1024 * 1024 * 1024
MAX_SCRIPT_SIZE = 2 * 1024 * 1024


def _regular(info):
    mode = info.external_attr >> 16
    return not info.is_dir() and stat.S_ISREG(mode) and not info.flag_bits & 1


def unpack(archive, destination):
    """Extract exactly the delivery whitelist without following archive paths."""
    destination = Path(destination)
    with zipfile.ZipFile(archive) as source:
        entries = source.infolist()
        names = [entry.filename for entry in entries]
        allowed = {'__main__.py', 'bundle.json'} | {'payload/' + name for name in FILES}
        if len(names) != len(set(names)) or set(names) != allowed or any(not _regular(i) for i in entries):
            raise ValueError('invalid bundle entries')
        metadata = source.getinfo('bundle.json')
        if metadata.file_size > 16384:
            raise ValueError('invalid bundle metadata')
        manifest = json.loads(source.read(metadata))
        if not isinstance(manifest, dict) or set(manifest) != {'schemaVersion', 'sha256'} or manifest['schemaVersion'] != 1:
            raise ValueError('invalid bundle metadata')
        digests = manifest['sha256']
        if not isinstance(digests, dict) or set(digests) != set(FILES):
            raise ValueError('invalid bundle digest inventory')
        for name in FILES:
            expected = digests[name]
            if (not isinstance(expected, str) or len(expected) != 64
                    or any(c not in '0123456789abcdef' for c in expected)):
                raise ValueError('invalid bundle digest')
            entry = source.getinfo('payload/' + name)
            limit = MAX_PACKAGE_SIZE if name == 'product.tar.gz' else MAX_SCRIPT_SIZE
            if entry.file_size > limit:
                raise ValueError('bundle entry exceeds size limit')
            # The destination names are constants, never archive-controlled paths.
            target = destination / name
            target.parent.mkdir(mode=0o700, parents=True, exist_ok=True)
            fd = os.open(target, os.O_WRONLY | os.O_CREAT | os.O_EXCL | os.O_NOFOLLOW, 0o600)
            digest = hashlib.sha256()
            size = 0
            with source.open(entry) as src, os.fdopen(fd, 'wb') as out:
                while True:
                    block = src.read(1024 * 1024)
                    if not block:
                        break
                    size += len(block)
                    if size > limit or size > entry.file_size:
                        raise ValueError('bundle entry exceeds declared size')
                    digest.update(block)
                    out.write(block)
            if size != entry.file_size or digest.hexdigest() != expected:
                raise ValueError('bundle integrity check failed')


def main():
    if sys.version_info < (3, 10):
        print('部署工具需要 Python 3.10 或更高版本。', file=sys.stderr)
        return 2
    arguments = sys.argv[1:]
    if '--guide' in arguments and arguments != ['--guide']:
        print('--guide 须单独使用。', file=sys.stderr)
        return 2
    if any(arg.startswith('--p') and '--package'.startswith(arg.split('=', 1)[0]) for arg in arguments):
        print('此单文件交付已内置软件包，不支持指定 --package。', file=sys.stderr)
        return 2
    try:
        with tempfile.TemporaryDirectory(prefix='powercomm-bundle-') as tmp:
            os.chmod(tmp, 0o700)
            unpack(Path(sys.argv[0]).resolve(strict=True), tmp)
            if arguments == ['--guide']:
                sys.stdout.write((Path(tmp) / 'ONE-CLICK.md').read_text(encoding='utf-8'))
                return 0
            sys.path.insert(0, tmp)
            try:
                from installer import main as install_main
                return install_main(arguments, embedded_package=Path(tmp) / 'product.tar.gz')
            finally:
                sys.path.remove(tmp)
    except (OSError, ValueError, zipfile.BadZipFile, json.JSONDecodeError):
        print('交付文件无法安全解包或完整性检查失败。', file=sys.stderr)
        return 1


if __name__ == '__main__':
    sys.exit(main())
