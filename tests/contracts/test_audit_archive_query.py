#!/usr/bin/env python3
"""Actual native archive/query CLI, original payloads and installed-safe wire contract."""
import argparse
from copy import deepcopy
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
import uuid
from test_alarm_inhibition import validator

ROOT = Path(__file__).resolve().parents[2]
parser = argparse.ArgumentParser(add_help=False)
parser.add_argument('--binary', default=str(ROOT / '.build/linux/server/tools/audit-retention/powercommscada-audit-retention'))
parser.add_argument('--fixture-binary', default=str(ROOT / '.build/linux/tests/unit/powercommscada_audit_archive_query_fixture'))
ARGS, rest = parser.parse_known_args()
sys.argv = [sys.argv[0]] + rest


def canonical(value):
    return json.dumps(value, ensure_ascii=False, sort_keys=True, separators=(',', ':')).encode()


class ArchiveQueryContracts(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory(prefix='audit-archive-query-')
        self.addCleanup(self.temporary.cleanup)
        self.root = Path(self.temporary.name)
        fixture = json.loads(subprocess.check_output([ARGS.fixture_binary], timeout=10))
        self.original = fixture['archive'];self.data = canonical(self.original)
        self.pin = hashlib.sha256(self.data).hexdigest();self.assertEqual(self.pin, fixture['archiveSha256'])
        self.archive = self.root / 'archive.json';self.archive.write_bytes(self.data);self.archive.chmod(0o600)
        catalog = json.loads((ROOT / 'contracts/audit/v1/classification.json').read_text())
        self.classification = hashlib.sha256(canonical(catalog)).hexdigest()
        self.assertEqual(fixture['classificationSha256'], self.classification)
        self.check = validator('audit/v1/archive-query-response.schema.json')
        self.environment = os.environ.copy()
        self.environment.pop('POWERCOMMSCADA_AUDIT_MAINTENANCE_PASSWORD', None)

    def call(self, extra, ok=True, path=None, pin=None, operation='query'):
        command = [ARGS.binary, operation, '--input', str(path or self.archive), '--expected-sha256', pin or self.pin] + extra
        result = subprocess.run(command, env=self.environment, capture_output=True, timeout=15)
        if ok:
            self.assertEqual(result.returncode, 0, result.stderr.decode())
            value = json.loads(result.stdout);self.check.validate(value)
            self.assertEqual(value['returnedCount'], len(value['records']))
            self.assertEqual(value['classificationSha256'], self.classification)
            self.assertLessEqual(len(result.stdout), 2*1024*1024 + 1)
            return value
        self.assertNotEqual(result.returncode, 0)
        self.assertEqual(result.stdout, b'')
        return None

    def test_explicit_scopes_and_exact_combined_filters(self):
        self.call([], False)
        self.call(['--scope', 'project'], False)
        self.call(['--scope', 'instance', '--project-id', 'project-a'], False)
        self.call(['--scope', 'all', '--project-id', 'project-a'], False)
        instance = self.call(['--scope', 'instance'])
        self.assertEqual(len(instance['records']), 2)
        self.assertTrue(all(not row['event']['projectId'] for row in instance['records']))
        page = self.call(['--scope', 'project', '--project-id', 'project-a', '--limit', '1', '--category', 'performance',
            '--level', 'warning', '--action', 'network.channel.window.warning', '--module-id', 'integration.forward.network',
            '--actor-id', 'system', '--subject-id', 'channel-a', '--outcome', 'success', '--stable-id', 'archive-row-3',
            '--request-id', 'request-shared', '--task-id', 'task-a', '--command-id', 'command-a', '--reason-code', 'sample_window',
            '--source-id', 'source-a', '--config-revision', 'revision-a', '--from-utc', '2025-01-01T00:00:01.000Z',
            '--until-utc', '2025-01-01T00:00:02.000Z'])
        self.assertEqual(page['returnedCount'], 1)
        self.assertEqual(page['records'][0]['sequence'], '9007199254740996')
        self.assertEqual(set(page['records'][0]['categories']), {'network', 'performance'})

    def test_original_records_and_uint64_both_orders(self):
        original = {row['sequence']: row for row in self.original['records']}
        for order in ('asc', 'desc'):
            rows = [];cursor = ''
            while True:
                args = ['--scope', 'all', '--limit', '2', '--order', order]
                if cursor:args += ['--cursor', cursor]
                page = self.call(args);rows.extend(page['records']);cursor = page['nextCursor']
                if not cursor:break
            expected = sorted(original, key=int, reverse=order=='desc')
            self.assertEqual([row['sequence'] for row in rows], expected)
            for row in rows:
                self.assertEqual({key:row[key] for key in ('sequence', 'event', 'payloadSha256')}, original[row['sequence']])
                self.assertEqual(row['event']['details']['sampledNanos'], 999999999)
                self.assertEqual(row['event']['details']['receivedBytes'], '18446744073709551615')
                self.assertEqual(row['event']['details']['currentDisplayName'], '通道采样核查')
                self.assertEqual(hashlib.sha256(canonical(row['event'])).hexdigest(), row['payloadSha256'])
        self.assertEqual(self.archive.read_bytes(), self.data)

    def test_cursor_binding_and_fully_verified_archive(self):
        first = self.call(['--scope', 'all', '--limit', '1'])
        cursor = first['nextCursor']
        self.call(['--scope', 'all', '--limit', '2', '--cursor', cursor], False)
        self.call(['--scope', 'all', '--limit', '1', '--category', 'network', '--cursor', cursor], False)
        self.call(['--scope', 'all', '--limit', '1', '--order', 'desc', '--cursor', cursor], False)
        other = deepcopy(self.original);other['archiveId'] = str(uuid.uuid4())
        path = self.root / 'other.json';path.write_bytes(canonical(other));path.chmod(0o600)
        other_pin = hashlib.sha256(path.read_bytes()).hexdigest()
        self.call(['--scope', 'all', '--limit', '1', '--cursor', cursor], False, path, other_pin)
        # Damage the last row and replace only the outer pin: no prefix may escape verification.
        other['records'][-1]['event']['actorId'] = 'tampered'
        path.write_bytes(canonical(other));other_pin = hashlib.sha256(path.read_bytes()).hexdigest()
        self.call(['--scope', 'all', '--limit', '1'], False, path, other_pin)
        self.call(['--scope', 'all'], False, pin='0'*64)

    def test_invalid_filters_never_emit_partial_rows(self):
        for extra in [ ['--limit', '0'], ['--limit', '101'], ['--limit', '+1'], ['--limit', '1.0'],
            ['--category', 'secrets'], ['--level', 'fatal'], ['--order', 'time'], ['--request-id', '../unsafe'], ['--actor-id', 'a'*65],
            ['--from-utc', '2025-01-01T00:00:00Z'], ['--cursor', 'broken'],
            ['--from-utc', '2025-01-01T00:00:01.000Z', '--until-utc', '2025-01-01T00:00:01.000Z'] ]:
            with self.subTest(extra=extra):self.call(['--scope', 'all'] + extra, False)
        for option in ('--host', '--database', '--username', '--policy', '--actor', '--after-sequence'):
            self.call(['--scope', 'all', option, 'unused'], False)

    def test_query_flags_cannot_change_cleanup_scope(self):
        before = set(self.root.iterdir())
        for operation in ('archive', 'verify', 'prune', 'cycle'):
            self.call(['--scope', 'project', '--project-id', 'project-a'], False, operation=operation)
        self.assertEqual(set(self.root.iterdir()), before)
        self.assertEqual(self.archive.read_bytes(), self.data)

    def test_private_file_and_link_guards(self):
        self.archive.chmod(0o644);self.call(['--scope', 'all'], False);self.archive.chmod(0o600)
        link = self.root / 'link.json';link.symlink_to(self.archive)
        self.call(['--scope', 'all'], False, path=link)
        hard = self.root / 'hard.json';os.link(self.archive, hard)
        self.call(['--scope', 'all'], False);hard.unlink()
        self.call(['--scope', 'all'])


if __name__ == '__main__':
    unittest.main()
