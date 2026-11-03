#!/usr/bin/env python3
"""Contract tests for the source-only stage report, with synthetic counters."""
import json
from pathlib import Path
import tempfile
import unittest
import run_open_loop_stages as runner


def sample(spec):
    expected = [('steady', spec['durationMs'], 10000)]
    if spec['warmupMs']:
        expected.insert(0, ('warmup', spec['warmupMs'], 10000))
    if spec['burstDurationMs']:
        expected.append(('burst', spec['burstDurationMs'], spec['burstPeriodMs']))
    stages = []
    for name, duration, period in expected:
        n = str(duration * spec['points'] // period)
        stages.append({'name': name, 'durationMs': str(duration), 'periodMs': str(period),
                       'elapsedMs': str(duration), 'drainMs': '0',
                       'planned': n, 'offered': n, 'submitted': n, 'protocolAccepted': n,
                       'sourceStageMet': True, 'missed': '0', 'submissionRejected': '0',
                       'protocolRejected': '0', 'pending': '0'})
    return {'kind': 'iec104-open-loop-source', 'complete': True, 'failure': '',
            'configuration': {'channels': 80, 'points': spec['points'], 'durationMs': spec['durationMs'],
                              'periodMs': 10000, 'warmupMs': spec['warmupMs'],
                              'burstDurationMs': spec['burstDurationMs'], 'burstPeriodMs': spec['burstPeriodMs']},
            'systemAcceptance': False, 'stages': stages}


class StageReportTest(unittest.TestCase):
    def test_fixed_100k_steady_and_burst(self):
        report = sample(runner.STAGES['100k'])
        self.assertEqual([s['planned'] for s in report['stages']], ['6000000', '72000000', '1200000'])
        self.assertTrue(runner.source_verdict(report, runner.STAGES['100k']))
        report['stages'][1]['missed'] = '1'
        self.assertFalse(runner.source_verdict(report, runner.STAGES['100k']))

    def test_source_only_can_never_approve_system(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            runner.write_atomic(root/'plan.json', {'schemaVersion': 1, 'kind': 'source-stage-plan',
                                 'channels': 80, 'periodMs': 10000, 'stages': runner.STAGES})
            for name, spec in runner.STAGES.items():
                directory = root/name
                directory.mkdir()
                (directory/'source.json').write_text(json.dumps(sample(spec)))
                (directory/'exit.json').write_text('{"exitCode": 0}')
                (directory/'invocation.json').write_text('{"sourceSha256": "test-fixture"}')
            summary = runner.summarize(root)
            self.assertTrue(summary['sourceEvidenceComplete'])
            self.assertFalse(summary['systemAcceptance'])
            self.assertTrue(summary['missingSystemEvidence'])
            (root/'50k'/'exit.json').unlink()
            summary = runner.summarize(root)
            self.assertFalse(summary['sourceEvidenceComplete'])
            self.assertEqual(summary['stages']['50k']['status'], 'source_failed')
            self.assertFalse(summary['systemAcceptance'])


if __name__ == '__main__':
    unittest.main()
