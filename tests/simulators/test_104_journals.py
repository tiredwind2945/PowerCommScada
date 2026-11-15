#!/usr/bin/env python3
import copy
import json
import pathlib
import tempfile
import unittest
import zlib
from verify_104_journals import audit, journal_lines, records


class JournalAuditTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.root = pathlib.Path(self.tmp.name)
        self.source = [dict(kind='submission', stage='steady', channel=0, requestId='1',
                            ioa=1, point=0, typeId=13, value=7, quality=0,
                            plannedNs='1000000000', submittedNs='1001000000'),
                       dict(kind='completion', channel=0, requestId='1', success=True)]
        self.samples = [dict(kind='sample', receivedNs='1050000000', connection='1',
                             ioa=1, typeId=13, cause=3, value=7, quality=0,
                             qualityPresent=True, test=False, negative=False, sourceTimeRaw='')]

    def write(self, name, role, rows, boot='test-boot', end=True):
        path = self.root / name
        all_rows = [dict(kind='header', role=role, schemaVersion=1,
                         clock='linux-steady-nanoseconds', bootId=boot), *rows]
        if end:
            all_rows.append(dict(kind='end', success=True))
        path.write_text(''.join(json.dumps(row) + '\n' for row in all_rows))
        return path

    def check(self, samples=None, source=None, **kwargs):
        source_path = self.write('source.jsonl', 'source', self.source if source is None else source)
        receiver = self.write('receiver.jsonl', 'receiver', self.samples if samples is None else samples, **kwargs)
        return audit(source_path, [receiver], 1, 1, self.root / 'report.json')

    def test_complete_stream(self):
        result = self.check()
        self.assertTrue(result['passed'])
        self.assertFalse(result['systemAcceptance'])
        self.assertEqual(result['receivers'][0]['p99CeilingMs'], 49)

    def test_missing_and_duplicate_are_failures(self):
        for rows in ([], self.samples * 2):
            with self.subTest(rows=rows):
                (self.root / 'report.json').unlink(missing_ok=True)
                self.assertFalse(self.check(rows)['passed'])

    def test_wrong_quality_type_value_and_order_are_failures(self):
        for field, value in [('value', 8), ('quality', 128), ('typeId', 1), ('test', True),
                             ('receivedNs', '1000000000'), ('sourceTimeRaw', '01')]:
            with self.subTest(field=field):
                (self.root / 'report.json').unlink(missing_ok=True)
                rows = copy.deepcopy(self.samples)
                rows[0][field] = value
                self.assertFalse(self.check(rows)['passed'])

    def test_truncation_and_clock_mismatch_rejected(self):
        for options in ({'end': False}, {'boot': 'other-boot'}):
            with self.subTest(options=options), self.assertRaises(ValueError):
                self.check(**options)

    def test_late_snapshot_cannot_regress_final_value(self):
        rows = copy.deepcopy(self.samples)
        stale = dict(rows[0], cause=20, value=6)
        rows.append(stale)
        self.assertFalse(self.check(rows)['passed'])

    def test_burst_backlog_deadline_cannot_use_final_extra_drain_wait(self):
        self.source += [dict(self.source[0], stage='burst', requestId='2', value=8,
                             plannedNs='1500000000', submittedNs='1501000000'),
                        dict(kind='completion', channel=0, requestId='2', success=True)]
        rows = self.samples + [dict(self.samples[0], value=8, receivedNs='31500000000')]
        result = self.check(rows)
        self.assertTrue(result['passed'])
        self.assertEqual(result['receivers'][0]['burstDrainAfterOfferedEndMs'], 30000)
        (self.root / 'report.json').unlink()
        rows[-1]['receivedNs'] = '31500000001'
        self.assertFalse(self.check(rows)['passed'])

    def test_local_completion_failure_is_not_delivery(self):
        self.source[1]['success'] = False
        with self.assertRaises(ValueError):
            self.check()

    def test_latency_threshold_not_averaged_away(self):
        self.samples[0]['receivedNs'] = '1101000001'
        self.assertFalse(self.check()['passed'])

    def test_parts_preserve_whole_stream_and_detect_gaps(self):
        path = self.write('parts', 'source', self.source, end=False)
        self.compressed('parts.part001', b'{"kind":"end","success":true}\n')
        self.assertEqual(len(list(records(path, 'source'))), 4)
        (self.root / 'parts.part001').rename(self.root / 'parts.part002')
        with self.assertRaises(ValueError):
            list(records(path, 'source'))

    def test_pipeline_stages_and_missing_stage(self):
        source = self.write('source', 'source', self.source)
        receiver = self.write('receiver', 'receiver', self.samples)
        rows = [dict(kind='input', cause=3, channel='input-0', ioa=1, typeId=13,
                     value=7, recordedNs='1010000000'),
                dict(kind='output-progress', load=True, stage=1, binding='target-1', recordedNs='1020000000')]
        gateway = self.write('gateway', 'gateway', rows)
        result = audit(source, [receiver], 1, 1, self.root / 'report.json', gateway=gateway)
        self.assertTrue(result['passed'])
        self.assertEqual(result['pipeline']['inputToSubmitP99Ms'], 10)
        self.assertEqual(result['receivers'][0]['submitToReceiveP99Ms'], 30)
        gateway = self.write('gateway-bad', 'gateway', rows[:1])
        result = audit(source, [receiver], 1, 1, self.root / 'report-bad.json', gateway=gateway)
        self.assertFalse(result['passed'])

    def compressed(self, name, raw):
        payload = len(raw).to_bytes(4, 'big') + zlib.compress(raw, 1)
        path = self.root / name
        path.write_bytes(b'104JZ1\n' + len(payload).to_bytes(4, 'big') + payload)
        return path

    def test_lossless_compressed_audit(self):
        source = self.write('source', 'source', self.source)
        receiver = self.write('receiver', 'receiver', self.samples)
        source = self.compressed('source.z', source.read_bytes())
        receiver = self.compressed('receiver.z', receiver.read_bytes())
        self.assertTrue(audit(source, [receiver], 1, 1, self.root / 'report.json')['passed'])

    def test_compression_integrity_and_bounds(self):
        good = self.compressed('good.z', b'{}\n').read_bytes()
        cases = [b'', good[:-1], good + b'\x00', b'104JZ1\n' + (131073).to_bytes(4, 'big'),
                 b'104JZ1\n' + (4).to_bytes(4, 'big') + (81921).to_bytes(4, 'big'),
                 good[:15] + bytes([good[15] ^ 0xff]) + good[16:]]
        for index, data in enumerate(cases):
            path = self.root / str(index)
            path.write_bytes(data)
            with self.subTest(index=index), self.assertRaises((ValueError, zlib.error)):
                list(records(path, 'source'))
        for raw in (b'x' * 16385, b'{}'):
            path = self.compressed('row.z', raw)
            with self.assertRaises(ValueError):
                list(journal_lines(path))


if __name__ == '__main__':
    unittest.main()
