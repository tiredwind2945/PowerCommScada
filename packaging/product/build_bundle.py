"""Create the single-file installer from an existing product archive."""
import hashlib
import json
import os
from pathlib import Path
import stat
import tempfile
import zipfile

from bootstrap import FILES, MAX_PACKAGE_SIZE, MAX_SCRIPT_SIZE
from package import extract_package, verify_package


def _add(archive, name, path, limit):
    descriptor = os.open(path, os.O_RDONLY | os.O_NOFOLLOW)
    with os.fdopen(descriptor, 'rb') as source:
        info = os.fstat(source.fileno())
        if not stat.S_ISREG(info.st_mode) or info.st_size > limit:
            raise ValueError('bundle input is not a bounded regular file')
        entry = zipfile.ZipInfo(name)
        entry.compress_type = zipfile.ZIP_DEFLATED
        entry.external_attr = (stat.S_IFREG | 0o600) << 16
        digest = hashlib.sha256()
        total = 0
        with archive.open(entry, 'w', force_zip64=True) as target:
            while True:
                block = source.read(1024 * 1024)
                if not block:
                    break
                total += len(block)
                if total > limit:
                    raise ValueError('bundle input exceeds size limit')
                digest.update(block)
                target.write(block)
        after = os.fstat(source.fileno())
        if (total != info.st_size or after.st_size != info.st_size
                or after.st_mtime_ns != info.st_mtime_ns):
            raise ValueError('bundle input changed while reading')
    return digest.hexdigest()


def _sha256(path):
    descriptor = os.open(path, os.O_RDONLY | os.O_NOFOLLOW)
    with os.fdopen(descriptor, 'rb') as source:
        info = os.fstat(source.fileno())
        if not stat.S_ISREG(info.st_mode) or info.st_size > MAX_PACKAGE_SIZE:
            raise ValueError('product archive is not a bounded regular file')
        digest = hashlib.sha256()
        for block in iter(lambda: source.read(1024 * 1024), b''):
            digest.update(block)
        return digest.hexdigest()


def build_bundle(package_path, output_path, product_dir=None):
    """Build from scripts inside a verified product archive, plus local bootstrap."""
    root = Path(product_dir) if product_dir else Path(__file__).resolve().parent
    package_path, output_path = Path(package_path), Path(output_path)
    archive_digest = _sha256(package_path)
    with tempfile.TemporaryDirectory(prefix='powercomm-bundle-source-') as temp:
        stage = Path(temp)
        extract_package(package_path, stage)
        manifest = verify_package(stage, check_runtime=False)
        component_root = stage / 'share/powercomm/product'
        for name in FILES:
            if name != 'product.tar.gz' and 'share/powercomm/product/' + name not in manifest['files']:
                raise ValueError('required installer file is absent from product manifest')
        fd = os.open(output_path, os.O_WRONLY | os.O_CREAT | os.O_EXCL | os.O_NOFOLLOW, 0o755)
        try:
            with os.fdopen(fd, 'w+b') as output:
                output.write(b'#!/usr/bin/env python3\n')
                with zipfile.ZipFile(output, 'w', allowZip64=True) as archive:
                    _add(archive, '__main__.py', root / 'bootstrap.py', MAX_SCRIPT_SIZE)
                    digests = {}
                    for name in FILES:
                        path = package_path if name == 'product.tar.gz' else component_root / name
                        digests[name] = _add(archive, 'payload/' + name, path,
                                             MAX_PACKAGE_SIZE if name == 'product.tar.gz' else MAX_SCRIPT_SIZE)
                    if digests['product.tar.gz'] != archive_digest:
                        raise ValueError('product archive changed during bundle creation')
                    info = zipfile.ZipInfo('bundle.json')
                    info.external_attr = (stat.S_IFREG | 0o600) << 16
                    archive.writestr(info, json.dumps({'schemaVersion': 1, 'sha256': digests},
                                                      sort_keys=True, separators=(',', ':')))
                output.flush()
                os.fsync(output.fileno())
        except BaseException:
            output_path.unlink(missing_ok=True)
            raise
    return output_path
