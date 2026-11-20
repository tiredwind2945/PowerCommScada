import hashlib
import json
import os
from pathlib import Path
import stat
import struct
import sys
import tempfile
import unittest
import zipfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from instance_backup import BackupError, Limits, Source, encode, stage_archive, verify_archive, write_archive


class InstanceBackupTests(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory()
        self.addCleanup(self.temporary.cleanup)
        self.root = Path(self.temporary.name)
        self.metadata = {"business": "forward", "database": "mysql", "sourceSchemaVersion": 63,
                         "producerVersion": "test-1", "sourceInstanceId": "source-1",
                         "snapshotTimeUtc": "2026-11-19T10:00:00.000Z", "coverage": "database_snapshot"}
        self.sources = []
        for index, (name, kind, data) in enumerate([
            ("restore-info.json", "metadata", b'{}'),
            ("records/catalog.json", "metadata", b'{}'),
            ("records/project.metadata.000000.ndjson", "records", b'{"name":"test"}\n'),
            ("credentials/login-material", "credential", b'synthetic-test-only'),
        ]):
            path = self.root / str(index)
            path.write_bytes(data)
            path.chmod(0o600)
            self.sources.append(Source(path, name, kind))
        self.output = self.root / "backup.zip"
        self.allowed = lambda: True

    def write(self, **kwargs):
        return write_archive(self.output, self.metadata, self.sources, control=self.allowed, **kwargs)

    def rewrite(self, transform):
        with zipfile.ZipFile(self.output) as archive:
            files = [(info, archive.read(info)) for info in archive.infolist()]
        self.output.unlink()
        with zipfile.ZipFile(self.output, "w", compression=zipfile.ZIP_DEFLATED) as archive:
            for info, data in transform(files):
                archive.writestr(info, data)

    def test_standard_zip_roundtrip_three_businesses_and_private_staging(self):
        for business in ("forward", "auxiliary", "central"):
            with self.subTest(business=business):
                self.metadata["business"] = business
                expected = self.write()
                self.assertEqual(stat.S_IMODE(self.output.stat().st_mode), 0o600)
                with zipfile.ZipFile(self.output) as archive:
                    self.assertIsNone(archive.testzip())
                    self.assertTrue(all(not info.flag_bits & 1 for info in archive.infolist()))
                self.assertEqual(verify_archive(self.output, control=self.allowed), expected)
                with stage_archive(self.output, self.root, control=self.allowed) as (manifest, stage):
                    self.assertEqual(manifest, expected)
                    for source in self.sources:
                        self.assertEqual((stage/source.name).read_bytes(), source.path.read_bytes())
                        self.assertEqual(stat.S_IMODE((stage/source.name).stat().st_mode), 0o600)
                self.assertFalse(stage.exists())
                self.output.unlink()

    def test_claimed_host_archive_requires_host_catalog(self):
        self.write()
        def promote(files):
            result = []
            for info, data in files:
                if info.filename == 'manifest.json':
                    manifest = json.loads(data)
                    manifest['metadata']['coverage'] = 'host_instance'
                    data = encode(manifest)
                result.append((info, data))
            return result
        self.rewrite(promote)
        with self.assertRaisesRegex(BackupError, 'HOST_CATALOG_REQUIRED'):
            verify_archive(self.output, control=self.allowed)

    def test_corruption_cleans_staging_and_never_yields(self):
        self.write()
        self.rewrite(lambda files: [(info, b'bad' if info.filename.startswith('credentials/') else data) for info, data in files])
        with self.assertRaises(BackupError):
            with stage_archive(self.output, self.root, control=self.allowed):
                self.fail("corrupt data reached consumer")
        self.assertEqual(list(self.root.glob('.restore-*')), [])

    def test_path_duplicate_and_symlink_entries_rejected(self):
        for name, mode in [("../escape", stat.S_IFREG), ("files/link", stat.S_IFLNK),
                           ("/absolute", stat.S_IFREG), ("files\\escape", stat.S_IFREG),
                           ("manifest.json", stat.S_IFREG)]:
            with self.subTest(name=name):
                self.write()
                with zipfile.ZipFile(self.output, "a") as archive:
                    info = zipfile.ZipInfo(name)
                    info.external_attr = (mode | 0o600) << 16
                    archive.writestr(info, b'bad')
                with self.assertRaises(BackupError):
                    verify_archive(self.output, control=self.allowed)
                self.output.unlink()

    def test_no_missing_or_unlisted_entries(self):
        self.write()
        self.rewrite(lambda files: [(i, d) for i, d in files if i.filename != 'restore-info.json'])
        with self.assertRaisesRegex(BackupError, 'INVENTORY_MISMATCH'):
            verify_archive(self.output, control=self.allowed)

    def test_unknown_version_and_duplicate_json_keys(self):
        for bad in [b'{"version":1,"version":1}', b'{"format":"wrong","version":9,"metadata":{},"entries":[]}']:
            self.write()
            self.rewrite(lambda files: [(i, bad if i.filename == 'manifest.json' else d) for i, d in files])
            with self.assertRaises(BackupError):
                verify_archive(self.output, control=self.allowed)
            self.output.unlink()

    def test_total_limits_apply_before_publication_and_unpack(self):
        with self.assertRaisesRegex(BackupError, 'SIZE_LIMIT'):
            self.write(limits=Limits(total=8))
        self.assertFalse(self.output.exists())
        self.assertEqual(list(self.root.glob('.backup-*')), [])
        self.write()
        with self.assertRaisesRegex(BackupError, 'SIZE_LIMIT'):
            verify_archive(self.output, limits=Limits(entry=2), control=self.allowed)

    def test_cancellation_and_missing_authorization(self):
        with self.assertRaisesRegex(BackupError, 'UNAUTHORIZED'):
            write_archive(self.output, self.metadata, self.sources)
        calls = 0
        def revoked():
            nonlocal calls
            calls += 1
            return calls < 4
        with self.assertRaisesRegex(BackupError, 'UNAUTHORIZED'):
            write_archive(self.output, self.metadata, self.sources, control=revoked)
        self.assertFalse(self.output.exists())

    def test_source_symlink_fifo_and_existing_destination_rejected(self):
        original = self.sources[-1]
        for kind in ('link', 'fifo'):
            path = self.root/kind
            if kind == 'link':
                path.symlink_to(original.path)
            else:
                os.mkfifo(path)
            self.sources[-1] = Source(path, original.name, original.kind)
            with self.assertRaises(BackupError):
                self.write()
        self.sources[-1] = original
        self.output.write_bytes(b'keep')
        with self.assertRaisesRegex(BackupError, 'DESTINATION_EXISTS'):
            self.write()
        self.assertEqual(self.output.read_bytes(), b'keep')

    def test_cannot_claim_full_host_from_database_snapshot(self):
        self.metadata['coverage'] = 'host_instance'
        with self.assertRaisesRegex(BackupError, 'MAINTENANCE_BOUNDARY_REQUIRED'):
            self.write()

    def test_truncation_and_trailing_content_rejected(self):
        self.write()
        original = self.output.read_bytes()
        for data in (original[:-1], original+b'extra', b'PK\x03\x04'):
            self.output.write_bytes(data)
            with self.assertRaises(BackupError):
                verify_archive(self.output, control=self.allowed)

    def test_streams_data_larger_than_copy_buffer(self):
        original = self.sources[-1]
        original.path.write_bytes(os.urandom(2 * 1024**2 + 17))
        manifest = self.write()
        self.assertEqual(manifest['entries'][-1]['size'], str(2 * 1024**2 + 17))
        self.assertEqual(manifest['entries'][-1]['sha256'], hashlib.sha256(original.path.read_bytes()).hexdigest())

    def test_unlisted_local_member_and_mismatched_header_rejected(self):
        self.write()
        original = self.output.read_bytes()
        # zipfile accepts self-extracting prefixes; this format must not.
        self.output.write_bytes(b'executable-prefix' + original)
        with self.assertRaises(BackupError):
            verify_archive(self.output, control=self.allowed)
        changed = bytearray(original)
        struct.pack_into('<I', changed, 14, 0)  # Local CRC differs from central CRC.
        self.output.write_bytes(changed)
        with self.assertRaises(BackupError):
            verify_archive(self.output, control=self.allowed)

    def test_zip64_end_records_are_verified(self):
        self.write()
        original = self.output.read_bytes()
        end = original[-22:]
        _, _, _, count, _, size, offset, _ = struct.unpack('<4s4H2IH', end)
        zip64_offset = len(original)-22
        extended = struct.pack('<4sQ2H2I4Q', b'PK\x06\x06', 44, 45, 45, 0, 0, count, count, size, offset)
        locator = struct.pack('<4sIQI', b'PK\x06\x07', 0, zip64_offset, 1)
        end64 = struct.pack('<4s4H2IH', b'PK\x05\x06', 0, 0, 0xffff, 0xffff, 0xffffffff, 0xffffffff, 0)
        self.output.write_bytes(original[:-22]+extended+locator+end64)
        verify_archive(self.output, control=self.allowed)

    def test_declared_hash_does_not_replace_native_domain_validation(self):
        # Container validation deliberately checks bytes only; install callers
        # must additionally invoke the native codec and source-binding checks.
        self.sources[2].path.write_bytes(b'not a valid typed record\n')
        self.write()
        self.assertEqual(verify_archive(self.output, control=self.allowed)['metadata']['coverage'], 'database_snapshot')


if __name__ == '__main__':
    unittest.main()
