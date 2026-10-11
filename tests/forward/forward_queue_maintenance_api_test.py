#!/usr/bin/env python3
"""Owned process regressions for queue dispositions, exact restore and auto policy.

All fixture writes are confined to the test's temporary SQLite databases. Real
IEC104 source and target peers use ephemeral loopback ports; no deployed service
or systemd unit is contacted. Optional OpenAPI mode checks actual responses.
"""
from __future__ import annotations

import argparse
import base64
from collections import Counter
import copy
import hashlib
import json
from pathlib import Path
import sqlite3
import sys
import unittest
from urllib.parse import urlencode, urlsplit

import management_api_test as common
import forward_policy_api_test as protocol

ROOT = Path(__file__).resolve().parents[2]
EXECUTABLE = ROOT / '.build/linux-forward/server/forward/powercomm-forwarderd'
WEB_ROOT = ROOT / 'web/forward/dist/client'
QUEUE = '/api/v1/forward-queue'
STORAGE = '/api/v1/storage'
VALIDATE_OPENAPI = False
CONTRACT_COUNTS = Counter()


class Tests(unittest.TestCase):
    setUp = common.ManagementApiTests.setUp
    wait_for = common.ManagementApiTests.wait_for
    save = common.ManagementApiTests.save
    validate = common.ManagementApiTests.validate
    apply = common.ManagementApiTests.apply
    wait_operation = common.ManagementApiTests.wait_operation
    configure = protocol.Tests.configure

    @classmethod
    def setUpClass(cls):
        common.EXECUTABLE, common.WEB_ROOT = EXECUTABLE, WEB_ROOT
        common.ManagementApiTests.setUpClass.__func__(cls)
        if VALIDATE_OPENAPI:
            from jsonschema import Draft202012Validator, FormatChecker
            cls.contract = json.loads((ROOT / 'contracts/forward/management/v1/openapi.json').read_text())
            cls.validator_type = Draft202012Validator
            cls.format_checker = FormatChecker()
            cls.validators = {}

    def api(self, path, method='GET', body=None, status=200, **kwargs):
        actual, headers, raw = self.service.request(path, method, body, **kwargs)
        self.assertEqual(actual, status, f'{method} {path}: {raw.decode(errors="replace")}\n{self.service.log()}')
        self.assertIn('application/json', headers['Content-Type'])
        payload = json.loads(raw)
        bare = urlsplit(path).path.removeprefix('/api/v1')
        checked = bare.startswith('/forward-queue') or bare.startswith('/storage') or bare.startswith('/config/history/') or bare == '/config/draft/restore'
        if VALIDATE_OPENAPI and checked:
            route = '/config/history/{revision}' if bare.startswith('/config/history/') else bare
            operation = self.contract['paths'][route][method.lower()]
            response = operation['responses'].get(str(status), operation['responses'].get('default'))
            self.assertIsNotNone(response, f'No documented response: {method} {route} {status}')
            while '$ref' in response:
                resolved = self.contract
                for part in response['$ref'][2:].split('/'):
                    resolved = resolved[part]
                response = resolved
            key = (method, route, status)
            if key not in self.validators:
                schema = {'components': self.contract['components'], **response['content']['application/json']['schema']}
                self.validator_type.check_schema(schema)
                self.validators[key] = self.validator_type(schema, format_checker=self.format_checker)
            errors = list(self.validators[key].iter_errors(payload))
            self.assertFalse(errors, f'OpenAPI {key}: ' + '; '.join(f'{list(error.absolute_path)}: {error.message}' for error in errors[:5]))
            CONTRACT_COUNTS[key] += 1
        if status >= 400:
            for field in ('code', 'message', 'traceId'):
                self.assertTrue(payload['error'][field])
            return payload['error']
        return payload['data']

    def config_db(self):
        return sqlite3.connect(self.service.data / 'forwarder.db', timeout=3)

    def outbox_path(self):
        authority = json.loads((self.service.data / 'authority.json').read_text())['changes'][-1]['state']
        return self.service.data / f"forwarding-authority-{authority['generation']}.db"

    def outbox_db(self):
        return sqlite3.connect(self.outbox_path(), timeout=3)

    def restart(self):
        self.service.start()
        self.wait_for(lambda: self.api('/api/v1/config/status'), lambda config: config['state'] == 'idle')

    def pending(self, values=(10, 20)):
        source, port, project, revision = self.configure(dict(mode='everyUpdate', durable=True))
        source.send([(value, 0) for value in values])
        state = self.wait_for(lambda: self.api(QUEUE), lambda queue: int(queue['activeCount']) >= len(values))
        return source, port, project, revision, state['activeScope']

    def change_project(self, project, name):
        candidate = copy.deepcopy(project)
        candidate['channels'][1]['name'] = name
        old = self.api('/api/v1/config/status')['activeRevision']
        saved = self.save(candidate)
        self.validate(saved['draftRevision'])
        self.apply(saved['draftRevision'], expected=old)
        return candidate, saved['draftRevision']

    def records(self, scope, after='0', limit=25):
        return self.api(QUEUE + '/records?' + urlencode(dict(scope=scope, after=after, limit=limit)))

    def disposition(self, scope, watermark, action='discardScope', channel=None):
        body = dict(action=action, scope=scope, expectedWatermark=watermark,
                    confirm=True, reason='Owned test exported and reviewed these exact records')
        if channel is not None:
            body['channelId'] = channel
        return body

    def policy_body(self, policy=None):
        storage = self.api(STORAGE)
        return dict(expectedDraftRevision=self.api('/api/v1/config/status')['draftRevision'],
                    expectedPolicyRevision=storage['policyRevision'], policy=policy or storage['policy'])

    def maintenance_body(self):
        storage = self.api(STORAGE)
        return dict(expectedDraftRevision=self.api('/api/v1/config/status')['draftRevision'],
                    expectedPolicyRevision=storage['policyRevision'], confirm=True)

    def test_authentication_strict_query_and_confirmation(self):
        scope = 'f' * 64
        paths = [QUEUE + '/scopes', QUEUE + '/records?scope=' + scope,
                 QUEUE + '/dispositions', '/api/v1/config/history/1']
        for path in paths:
            self.api(path, authenticated=False, status=401)
        self.api(QUEUE + '/dispositions', 'POST', self.disposition(scope, 'a' * 64), authenticated=False, status=401)
        for path, code in [
            (QUEUE + '/scopes?unknown=1', 'INVALID_QUERY'),
            (QUEUE + '/scopes?limit=2&limit=3', 'INVALID_QUERY'),
            (QUEUE + '/scopes?offset=-1', 'INVALID_PAGINATION'),
            (QUEUE + '/dispositions?limit=101', 'INVALID_PAGINATION'),
            (QUEUE + '/records', 'INVALID_QUERY'),
            (QUEUE + '/records?scope=bad', 'INVALID_QUERY'),
            (QUEUE + '/records?scope=' + scope + '&after=1e3', 'INVALID_PAGINATION'),
            (QUEUE + '/records?scope=' + scope + '&after=9223372036854775808', 'INVALID_QUERY'),
            ('/api/v1/config/history/1?unknown=1', 'INVALID_QUERY'),
        ]:
            self.assertEqual(self.api(path, status=400)['code'], code)
        body = self.disposition(scope, 'a' * 64)
        for invalid in ({**body, 'confirm': False}, {**body, 'unknown': 1},
                        {**body, 'reason': ''}, {**body, 'reason': 'x' * 257}, {**body, 'scope': 'bad'},
                        {**body, 'channelId': 'unused'}, {**body, 'expectedWatermark': 1}):
            self.api(QUEUE + '/dispositions', 'POST', invalid, status=400)
        empty = self.disposition(scope, self.records(scope)['contentWatermark'])
        self.assertEqual(self.api(QUEUE + '/dispositions', 'POST', empty, status=404)['code'], 'QUEUE_SCOPE_NOT_FOUND')
        self.assertEqual(self.api(QUEUE + '/dispositions')['total'], 0)

    def test_old_scope_raw_export_exact_big_cursor_watermark_and_atomic_audit(self):
        _, _, project, _, scope = self.pending((11,))
        self.service.stop()
        with self.outbox_db() as db:
            rows = db.execute('SELECT id,payload FROM requests WHERE scope=? ORDER BY id', (scope,)).fetchall()
            original = rows[0][1].encode() if isinstance(rows[0][1], str) else rows[0][1]
            # Graceful endpoint shutdown can append an invalidation after the observations.
            # Preserve every real record and its order while moving the whole cursor range.
            for index, row in enumerate(rows):
                db.execute('UPDATE requests SET id=? WHERE id=?', (9007199254740993 + index, row[0]))
            db.execute("UPDATE sqlite_sequence SET seq=? WHERE name='requests'", (9007199254740992 + len(rows),))
        self.restart()
        self.change_project(project, 'New target name changes exact configuration scope')
        page = self.records(scope, limit=1)
        item = page['items'][0]
        self.assertEqual(item['id'], '9007199254740993')
        self.assertEqual(base64.b64decode(item['payloadBase64'], validate=True), original)
        self.assertEqual(item['actualSha256'], hashlib.sha256(original).hexdigest())
        self.assertTrue(item['valid']); self.assertFalse(item['isolated'])
        listed = self.api(QUEUE + '/scopes?limit=100')
        entry = next(item for item in listed['items'] if item['scope'] == scope)
        self.assertFalse(entry['active']); self.assertEqual(entry['contentWatermark'], page['contentWatermark'])
        active = self.api(QUEUE)['activeScope']
        # Active scope is protected even if it currently has no pending records.
        self.assertEqual(self.api(QUEUE + '/dispositions', 'POST', self.disposition(active, 'a' * 64), status=409)['code'], 'ACTIVE_SCOPE_PROTECTED')
        stale = self.disposition(scope, page['contentWatermark'])
        with self.outbox_db() as db:
            db.execute('INSERT INTO requests(scope,channel,payload,sha256,bytes,stored_at) SELECT scope,channel,payload,sha256,bytes,stored_at FROM requests WHERE id=9007199254740993')
        self.assertEqual(self.api(QUEUE + '/dispositions', 'POST', stale, status=409)['code'], 'QUEUE_CONTENT_CONFLICT')
        first = self.records(scope, limit=1)
        self.assertEqual(first['nextAfter'], '9007199254740993')
        second = self.records(scope, after=first['nextAfter'], limit=1)
        self.assertEqual(second['items'][0]['id'], '9007199254740994')
        current = self.disposition(scope, first['contentWatermark'])
        with self.outbox_db() as db:
            expected_count, expected_last = db.execute('SELECT COUNT(*),MAX(id) FROM requests WHERE scope=?', (scope,)).fetchone()
            db.execute("CREATE TRIGGER fail_disposition BEFORE INSERT ON dispositions BEGIN SELECT RAISE(ABORT,'test failure'); END")
        self.api(QUEUE + '/dispositions', 'POST', current, status=503)
        self.assertEqual(self.records(scope)['contentWatermark'], current['expectedWatermark'])
        self.assertEqual(self.api(QUEUE + '/dispositions')['total'], 0)
        with self.outbox_db() as db:
            self.assertEqual(db.execute('SELECT COUNT(*) FROM requests WHERE scope=?', (scope,)).fetchone()[0], expected_count)
            db.execute('DROP TRIGGER fail_disposition')
        result = self.api(QUEUE + '/dispositions', 'POST', current)
        self.assertEqual(result['remainingCount'], '0')
        evidence = result['disposition']
        self.assertEqual(evidence['records'], str(expected_count)); self.assertEqual(evidence['firstId'], '9007199254740993')
        self.assertEqual(evidence['lastId'], str(expected_last)); self.assertEqual(evidence['actor'], 'single-admin-token')
        self.assertEqual(self.api(QUEUE + '/dispositions')['items'][0], evidence)
        self.assertEqual(self.api(QUEUE)['lastDisposition'], evidence)
        self.assertEqual(self.records(scope)['items'], [])

    def test_active_corrupt_head_quarantine_preserves_original_and_rolls_back_failed_audit(self):
        _, _, _, _, scope = self.pending()
        self.service.stop()
        with self.outbox_db() as db:
            head = db.execute('SELECT id,channel FROM requests WHERE scope=? ORDER BY id LIMIT 1', (scope,)).fetchone()
            db.execute("UPDATE requests SET payload='{broken-original',sha256='invalid-checksum' WHERE id=?", (head[0],))
        self.restart()
        page = self.records(scope)
        bad = page['items'][0]
        self.assertFalse(bad['valid']); self.assertTrue(bad['head'])
        self.assertEqual(base64.b64decode(bad['payloadBase64']), b'{broken-original')
        body = self.disposition(scope, page['contentWatermark'], 'quarantineHead', head[1])
        with self.outbox_db() as db:
            db.execute("CREATE TRIGGER fail_disposition BEFORE INSERT ON dispositions BEGIN SELECT RAISE(ABORT,'test failure'); END")
        self.api(QUEUE + '/dispositions', 'POST', body, status=503)
        self.assertFalse(self.records(scope)['items'][0]['isolated'])
        with self.outbox_db() as db:
            db.execute('DROP TRIGGER fail_disposition')
        before = self.api(QUEUE)
        result = self.api(QUEUE + '/dispositions', 'POST', body)
        after = self.api(QUEUE)
        self.assertEqual(after['count'], before['count']); self.assertEqual(after['bytes'], before['bytes'])
        self.assertEqual(after['isolatedCount'], '1'); self.assertEqual(result['disposition']['records'], '1')
        rows = self.records(scope)['items']
        self.assertTrue(rows[0]['isolated']); self.assertFalse(rows[0]['head'])
        self.assertEqual(base64.b64decode(rows[0]['payloadBase64']), b'{broken-original')
        self.assertTrue(rows[1]['head']); self.assertTrue(rows[1]['valid'])
        healthy = self.disposition(scope, self.records(scope)['contentWatermark'], 'quarantineHead', head[1])
        self.assertEqual(self.api(QUEUE + '/dispositions', 'POST', healthy, status=409)['code'], 'QUEUE_HEAD_VALID')
        self.assertEqual(self.api(QUEUE + '/dispositions')['total'], 1)

    def test_exact_historical_restore_and_maintenance_preserve_pending_source_revision(self):
        _, port, original, source_revision, scope = self.pending()
        second, _ = self.change_project(original, 'Second configuration')
        third, active_revision = self.change_project(second, 'Third configuration')
        for index in range(3):
            draft = copy.deepcopy(third)
            draft['channels'][1]['name'] = f'Unsaved active candidate {index}'
            self.save(draft)
        config = self.api('/api/v1/config/status')
        self.assertNotIn(source_revision, [config['draftRevision'], config['activeRevision'], config['previousRevision'], config['validatedRevision']])
        # A newer identical JSON revision with a broken original digest must not
        # replace the older intact recovery source during retention selection.
        with self.config_db() as db:
            created = db.execute('SELECT created_at FROM revisions WHERE id=?', (source_revision,)).fetchone()[0]
            db.execute("INSERT INTO revisions(project,sha256,status,created_at) SELECT project,?,'draft',? FROM revisions WHERE id=?", ('f' * 64, created, source_revision))
            damaged_duplicate = str(db.execute('SELECT last_insert_rowid()').fetchone()[0])
        for index in range(2):
            draft = copy.deepcopy(third); draft['channels'][1]['name'] = f'After corrupt historic copy {index}'
            self.save(draft)
        before_queue = self.records(scope)
        body = self.policy_body()
        body['policy'].update(revisionCount=2, operationsCount=1, auditCount=2, importHistoryCount=1, logsCount=1)
        self.api(STORAGE + '/policy', 'PUT', body)
        preview = self.api(STORAGE)
        self.assertGreaterEqual(preview['preview']['protectedRevisions']['queueSourceRevisionCount'], 1)
        self.api(STORAGE + '/maintenance', 'POST', self.maintenance_body())
        self.assertEqual(self.records(scope)['contentWatermark'], before_queue['contentWatermark'])
        historical = self.api(f'/api/v1/config/history/{source_revision}')
        self.assertEqual(historical['project'], original); self.assertEqual(historical['forwardScope'], scope)
        self.assertEqual(self.api(f'/api/v1/config/history/{damaged_duplicate}', status=404)['code'], 'NOT_FOUND')
        current = self.api('/api/v1/config/status')
        restore = dict(revision=source_revision, expectedDraftRevision=current['draftRevision'], expectedScope=scope)
        self.assertEqual(self.api('/api/v1/config/draft/restore', 'POST', {**restore, 'expectedScope': 'f' * 64}, status=409)['code'], 'SCOPE_CONFLICT')
        self.assertEqual(self.api('/api/v1/config/draft/restore', 'POST', {**restore, 'expectedDraftRevision': '1'}, status=409)['code'], 'REVISION_CONFLICT')
        self.api('/api/v1/config/draft/restore', 'POST', {**restore, 'unknown': True}, status=400)
        restored = self.api('/api/v1/config/draft/restore', 'POST', restore)
        self.assertEqual(restored['project'], original); self.assertEqual(restored['activeRevision'], active_revision)
        self.assertEqual(self.records(scope)['contentWatermark'], before_queue['contentWatermark'])
        self.validate(restored['draftRevision']); self.apply(restored['draftRevision'], expected=active_revision)
        self.assertEqual(self.api(QUEUE)['activeScope'], scope)
        target = protocol.Target(port); self.addCleanup(target.close)
        self.assertEqual(target.values(2), [(10.0, 0), (20.0, 0)])
        self.wait_for(lambda: self.api(QUEUE), lambda queue: queue['activeCount'] == '0')

    def test_automatic_policy_defaults_bounds_cas_restart_and_no_immediate_cleanup(self):
        before = self.api(STORAGE)
        self.assertEqual(before['schemaVersion'], 3)
        self.assertFalse(before['policy']['autoMaintenanceEnabled'])
        self.assertEqual(before['autoMaintenance']['state'], 'disabled')
        self.assertEqual(before['usage']['warningFreeBytes'], '268435456')
        body = self.policy_body()
        for key, value in [('autoMaintenanceEnabled', 1), ('autoMaintenanceIntervalMinutes', 4),
                           ('autoMaintenanceIntervalMinutes', 1441), ('autoMaintenanceBatchRows', 9),
                           ('autoMaintenanceBatchRows', 1001), ('lowSpaceWarningMiB', 63), ('lowSpaceWarningMiB', 8193)]:
            invalid = copy.deepcopy(body); invalid['policy'][key] = value
            self.api(STORAGE + '/policy', 'PUT', invalid, status=400)
        enabled = copy.deepcopy(body)
        enabled['policy'].update(autoMaintenanceEnabled=True, autoMaintenanceIntervalMinutes=5,
                                 autoMaintenanceBatchRows=10, lowSpaceWarningMiB=8192)
        updated = self.api(STORAGE + '/policy', 'PUT', enabled)
        self.assertTrue(updated['autoMaintenance']['enabled']); self.assertEqual(updated['autoMaintenance']['state'], 'waiting')
        self.assertIsNotNone(updated['autoMaintenance']['nextRunAt']); self.assertIsNone(updated['lastMaintenance'])
        self.assertEqual(updated['usage']['warningFreeBytes'], '8589934592')
        self.assertEqual(updated['usage']['minimumFreeBytes'], '67108864')
        self.assertEqual(self.api(STORAGE + '/policy', 'PUT', enabled, status=409)['code'], 'POLICY_REVISION_CONFLICT')
        self.service.stop(); self.restart()
        restarted = self.api(STORAGE)
        self.assertEqual(restarted['policy'], enabled['policy']); self.assertEqual(restarted['policyRevision'], updated['policyRevision'])
        self.assertEqual(restarted['autoMaintenance']['state'], 'waiting'); self.assertIsNone(restarted['lastMaintenance'])
        self.assertIsNone(restarted['autoMaintenance']['lastAttemptAt'])
        disabled = self.policy_body(); disabled['policy']['autoMaintenanceEnabled'] = False
        result = self.api(STORAGE + '/policy', 'PUT', disabled)
        self.assertEqual(result['autoMaintenance']['state'], 'disabled'); self.assertIsNone(result['autoMaintenance']['nextRunAt'])

    def test_oversized_corruption_export_is_bounded_and_discard_is_blocked(self):
        _, _, project, _, scope = self.pending((1,))
        self.change_project(project, 'New scope')
        raw = b'x' * 40000
        with self.outbox_db() as db:
            db.execute('UPDATE requests SET payload=? WHERE scope=?', (raw, scope))
        page = self.records(scope)
        self.assertIsNone(page['contentWatermark'])
        row = page['items'][0]
        self.assertTrue(row['exportTruncated']); self.assertFalse(row['valid']); self.assertIsNone(row['actualSha256'])
        self.assertEqual(len(base64.b64decode(row['payloadBase64'])), 32768)
        self.assertEqual(row['bytes'], '40000')
        body = self.disposition(scope, 'a' * 64)
        self.assertEqual(self.api(QUEUE + '/dispositions', 'POST', body, status=409)['code'], 'QUEUE_EXPORT_INCOMPLETE')
        self.assertEqual(self.api(QUEUE + '/dispositions')['total'], 0)
        with self.outbox_db() as db:
            self.assertEqual(db.execute('SELECT length(CAST(payload AS BLOB)) FROM requests WHERE scope=?', (scope,)).fetchone()[0], 40000)


def main():
    global EXECUTABLE, WEB_ROOT, VALIDATE_OPENAPI
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--executable', type=Path, default=EXECUTABLE)
    parser.add_argument('--web-root', type=Path, default=WEB_ROOT)
    parser.add_argument('--validate-openapi', action='store_true')
    options, remaining = parser.parse_known_args()
    EXECUTABLE, WEB_ROOT = options.executable.resolve(), options.web_root.resolve()
    VALIDATE_OPENAPI = options.validate_openapi
    program = unittest.main(argv=[sys.argv[0], *remaining], verbosity=2, exit=False)
    if VALIDATE_OPENAPI:
        print('Validated queue/maintenance OpenAPI responses:', sum(CONTRACT_COUNTS.values()))
        print(json.dumps([dict(method=key[0], path=key[1], status=key[2], count=count)
                          for key, count in sorted(CONTRACT_COUNTS.items())]))
    return 0 if program.result.wasSuccessful() else 1


if __name__ == '__main__':
    sys.exit(main())
