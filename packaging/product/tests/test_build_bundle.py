import contextlib
import io
import os
from pathlib import Path
import stat
import json
import shutil
import tarfile
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch
import zipfile

from fixtures import PRODUCT, make_package, update_manifest
import bootstrap
import build_bundle


class BundleTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.root = Path(self.tmp.name)
        self.package = self.root / 'package.tar.gz'
        self.stage = self.root / 'stage'
        manifest = make_package(self.stage)
        for name in bootstrap.FILES:
            if name == 'product.tar.gz':
                continue
            relative = 'share/powercomm/product/' + name
            path = self.stage / relative
            if relative not in manifest['files']:
                path.parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(PRODUCT / name, path)
                path.chmod(0o644)
                manifest['files'][relative] = {'components': ['Scada']}
        (self.stage / 'manifest.json').write_text(json.dumps(manifest))
        update_manifest(self.stage)
        with tarfile.open(self.package, 'w:gz') as archive:
            for path in sorted(self.stage.rglob('*')):
                archive.add(path, arcname=path.relative_to(self.stage).as_posix(), recursive=False)
        self.output = self.root / 'installer.pyz'
        build_bundle.build_bundle(self.package, self.output)

    def test_embedded_files_match_and_launch_help(self):
        destination = self.root / 'unpacked'
        destination.mkdir(mode=0o700)
        bootstrap.unpack(self.output, destination)
        self.assertEqual((destination / 'product.tar.gz').read_bytes(), self.package.read_bytes())
        self.assertEqual((destination / 'deploy.py').read_bytes(), (self.stage / 'share/powercomm/product/deploy.py').read_bytes())
        self.assertEqual((destination / 'deploy.py').stat().st_mode & 0o777, 0o600)
        result = subprocess.run([sys.executable, str(self.output), '--help'], capture_output=True, text=True)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn('--business', result.stdout)
        self.assertIn('--directory', result.stdout)

    def test_guide_displays_verified_embedded_document_without_install(self):
        result = subprocess.run([sys.executable, str(self.output), '--guide'], capture_output=True, text=True)
        self.assertEqual(result.returncode, 0, result.stderr)
        expected = (self.stage / 'share/powercomm/product/ONE-CLICK.md').read_text()
        self.assertEqual(result.stdout, expected)
        bad = subprocess.run([sys.executable, str(self.output), '--guide', '--check'], capture_output=True, text=True)
        self.assertEqual(bad.returncode, 2)

    def test_package_argument_is_reserved(self):
        for argument in ('--package', '--package=other', '--pack=other'):
            result = subprocess.run([sys.executable, str(self.output), argument], capture_output=True, text=True)
            self.assertEqual(result.returncode, 2)

    def test_extra_path_duplicate_symlink_and_changed_payload_rejected(self):
        with zipfile.ZipFile(self.output) as source:
            entries = [(i, source.read(i)) for i in source.infolist()]
        for variant in ('extra', 'duplicate', 'symlink', 'changed'):
            candidate = self.root / (variant + '.zip')
            with zipfile.ZipFile(candidate, 'w') as out:
                for info, data in entries:
                    if variant == 'symlink' and info.filename == 'payload/deploy.py':
                        info.external_attr = (stat.S_IFLNK | 0o777) << 16
                    if variant == 'changed' and info.filename == 'payload/deploy.py':
                        data += b'corruption'
                    out.writestr(info, data)
                if variant == 'extra':
                    out.writestr('../escape', b'x')
                if variant == 'duplicate':
                    with contextlib.redirect_stderr(io.StringIO()):
                        out.writestr(entries[0][0], entries[0][1])
            dest = self.root / ('out-' + variant)
            dest.mkdir()
            with self.subTest(variant=variant), self.assertRaises(ValueError):
                bootstrap.unpack(candidate, dest)
        self.assertFalse((self.root / 'escape').exists())

    def test_old_python_is_rejected_before_unpacking(self):
        with patch.object(bootstrap.sys, 'version_info', (3, 8)), patch.object(bootstrap, 'unpack') as unpack, contextlib.redirect_stderr(io.StringIO()) as errors:
            self.assertEqual(bootstrap.main(), 2)
        self.assertIn('Python 3.10', errors.getvalue())
        unpack.assert_not_called()

    def test_scripts_come_from_verified_archive_not_build_source(self):
        altered_source = self.root / 'altered-source'
        altered_source.mkdir()
        shutil.copyfile(PRODUCT / 'bootstrap.py', altered_source / 'bootstrap.py')
        (altered_source / 'deploy.py').write_text('changed after package build')
        output = self.root / 'from-archive.pyz'
        build_bundle.build_bundle(self.package, output, product_dir=altered_source)
        destination = self.root / 'from-archive'
        destination.mkdir()
        bootstrap.unpack(output, destination)
        self.assertEqual((destination / 'deploy.py').read_bytes(),
                         (self.stage / 'share/powercomm/product/deploy.py').read_bytes())

    def test_manifest_mismatch_blocks_bundle(self):
        (self.stage / 'share/powercomm/product/deploy.py').write_text('tampered')
        bad = self.root / 'tampered.tar.gz'
        with tarfile.open(bad, 'w:gz') as archive:
            for path in sorted(self.stage.rglob('*')):
                archive.add(path, arcname=path.relative_to(self.stage).as_posix(), recursive=False)
        with self.assertRaises(ValueError):
            build_bundle.build_bundle(bad, self.root / 'tampered.pyz')
        self.assertFalse((self.root / 'tampered.pyz').exists())

    def test_bad_product_archive_rejected(self):
        bad = self.root / 'bad.tar.gz'
        bad.write_bytes(b'not a tar archive')
        with self.assertRaises((ValueError, tarfile.TarError)):
            build_bundle.build_bundle(bad, self.root / 'bad.pyz')
        self.assertFalse((self.root / 'bad.pyz').exists())

    def test_builder_refuses_existing_output(self):
        before = self.output.read_bytes()
        with self.assertRaises(FileExistsError):
            build_bundle.build_bundle(self.package, self.output)
        self.assertEqual(self.output.read_bytes(), before)


if __name__ == '__main__':
    unittest.main()
