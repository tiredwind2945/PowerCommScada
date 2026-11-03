#!/usr/bin/env python3
"""Run the fixed IEC104 source stages and retain source-only evidence.

The isolated SCADA/Forward engineering and browsers are provisioned separately.
This runner intentionally cannot claim system acceptance from source counters.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import time

STAGES = {
    '10k': {'points': 10000, 'durationMs': 1800000, 'warmupMs': 0, 'burstDurationMs': 0, 'burstPeriodMs': 0},
    '50k': {'points': 50000, 'durationMs': 1800000, 'warmupMs': 0, 'burstDurationMs': 0, 'burstPeriodMs': 0},
    '100k': {'points': 100000, 'durationMs': 7200000, 'warmupMs': 600000,
             'burstDurationMs': 60000, 'burstPeriodMs': 5000},
}
MISSING = ['formal publication and TLS activation', 'Forward accepted updates and rejection counters',
           'center applied updates, gaps and final values', 'browser presentation latency',
           'restart and fault isolation', 'CPU, RSS, browser heap and queue stability',
           '80 simultaneous interrogations and channel reconnect']


def write_atomic(path, value):
    temp = path.with_suffix(path.suffix + '.tmp')
    with temp.open('x', encoding='utf-8') as stream:
        json.dump(value, stream, ensure_ascii=False, indent=2)
        stream.write('\n')
        stream.flush()
        os.fsync(stream.fileno())
    os.replace(temp, path)


def source_verdict(data, spec):
    expected = [('steady', spec['durationMs'], 10000)]
    if spec['warmupMs']:
        expected.insert(0, ('warmup', spec['warmupMs'], 10000))
    if spec['burstDurationMs']:
        expected.append(('burst', spec['burstDurationMs'], spec['burstPeriodMs']))
    config = data.get('configuration', {})
    if (data.get('kind') != 'iec104-open-loop-source' or data.get('complete') is not True
        or data.get('failure') or config.get('channels') != 80 or config.get('points') != spec['points']
        or config.get('durationMs') != spec['durationMs'] or config.get('periodMs') != 10000
        or config.get('warmupMs') != spec['warmupMs'] or config.get('burstDurationMs') != spec['burstDurationMs']
        or config.get('burstPeriodMs') != spec['burstPeriodMs'] or data.get('systemAcceptance') is not False):
        return False
    actual = data.get('stages')
    if not isinstance(actual, list) or len(actual) != len(expected):
        return False
    for result, (name, duration, period) in zip(actual, expected):
        planned = duration * spec['points'] // period
        try:
            elapsed = int(result.get('elapsedMs', '-1'))
            drain = int(result.get('drainMs', '-1'))
        except (ValueError, TypeError):
            return False
        if (result.get('name') != name or result.get('durationMs') != str(duration) or elapsed < duration
            or drain < 0 or (name == 'burst' and drain > 60000)
            or result.get('periodMs') != str(period) or result.get('planned') != str(planned)
            or result.get('offered') != str(planned) or result.get('submitted') != str(planned)
            or result.get('protocolAccepted') != str(planned) or result.get('sourceStageMet') is not True
            or any(result.get(key) != '0' for key in ('missed', 'submissionRejected', 'protocolRejected', 'pending'))):
            return False
    return True


def load_plan(root):
    plan = json.loads((root / 'plan.json').read_text(encoding='utf-8'))
    if plan != {'schemaVersion': 1, 'kind': 'source-stage-plan', 'channels': 80,
                'periodMs': 10000, 'stages': STAGES}:
        raise ValueError('Plan does not match fixed source-stage specification')
    return plan


def summarize(root):
    load_plan(root)
    stages = {}
    for name, spec in STAGES.items():
        path = root / name / 'source.json'
        if not path.is_file():
            stages[name] = {'status': 'missing'}
            continue
        raw = path.read_bytes()
        try:
            value = json.loads(raw)
            exit_result = json.loads((path.parent / 'exit.json').read_text(encoding='utf-8'))
            invocation = json.loads((path.parent / 'invocation.json').read_text(encoding='utf-8'))
            passed = (exit_result.get('exitCode') == 0 and bool(invocation.get('sourceSha256'))
                      and source_verdict(value, spec))
        except (OSError, ValueError, TypeError, AttributeError):
            passed = False
        stages[name] = {'status': 'source_passed' if passed else 'source_failed',
                        'sha256': hashlib.sha256(raw).hexdigest(), 'evidence': str(path)}
    report = {'schemaVersion': 1, 'kind': 'source-stage-summary', 'stages': stages,
              'sourceEvidenceComplete': all(v['status'] == 'source_passed' for v in stages.values()),
              'systemAcceptance': False, 'missingSystemEvidence': MISSING}
    write_atomic(root / 'summary.json', report)
    return report


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest='command', required=True)
    create = commands.add_parser('create', help='Create a new immutable fixed-load plan')
    create.add_argument('--output', type=Path, required=True)
    run = commands.add_parser('run-stage', help='Run one stage after the isolated project is provisioned')
    run.add_argument('--output', type=Path, required=True)
    run.add_argument('--stage', choices=STAGES, required=True)
    run.add_argument('--source', type=Path, required=True)
    run.add_argument('--port-base', type=int, default=30000)
    show = commands.add_parser('summary', help='Recompute source-only summary; never declares system acceptance')
    show.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    root = args.output.resolve()
    try:
        if args.command == 'create':
            root.mkdir(parents=True, exist_ok=False)
            write_atomic(root / 'plan.json', {'schemaVersion': 1, 'kind': 'source-stage-plan',
                         'channels': 80, 'periodMs': 10000, 'stages': STAGES})
            print(json.dumps(summarize(root), ensure_ascii=False))
            return 0
        load_plan(root)
        if args.command == 'summary':
            print(json.dumps(summarize(root), ensure_ascii=False))
            return 0
        index = list(STAGES).index(args.stage)
        previous = list(STAGES)[:index]
        state = summarize(root)
        if any(state['stages'][name]['status'] != 'source_passed' for name in previous):
            raise ValueError('Earlier fixed-load source stages must pass before the next stage')
        if args.port_base < 1024 or args.port_base + 79 > 65535:
            raise ValueError('Port range must fit 80 valid loopback listeners')
        source = args.source.resolve(strict=True)
        stage_root = root / args.stage
        stage_root.mkdir(exist_ok=False)
        spec = STAGES[args.stage]
        command = [str(source), '--channels', '80', '--points', str(spec['points']),
                   '--port-base', str(args.port_base), '--period-ms', '10000',
                   '--duration-ms', str(spec['durationMs']), '--warmup-ms', str(spec['warmupMs']),
                   '--burst-duration-ms', str(spec['burstDurationMs']), '--burst-period-ms', str(spec['burstPeriodMs']),
                   '--output', str(stage_root / 'source.json')]
        write_atomic(stage_root / 'invocation.json', {'command': command, 'sourceSha256': hashlib.sha256(source.read_bytes()).hexdigest(),
                                                     'startedUnixSeconds': time.time()})
        timeout = (spec['durationMs'] + spec['warmupMs'] + spec['burstDurationMs']) / 1000 + 420
        with (stage_root / 'source.log').open('xb') as log:
            try:
                result = subprocess.run(command, stdout=log, stderr=subprocess.STDOUT, timeout=timeout, check=False)
                code = result.returncode
            except subprocess.TimeoutExpired:
                code = 124
        write_atomic(stage_root / 'exit.json', {'exitCode': code, 'finishedUnixSeconds': time.time()})
        report = summarize(root)
        return 0 if code == 0 and report['stages'][args.stage]['status'] == 'source_passed' else 1
    except (OSError, ValueError, json.JSONDecodeError) as exc:
        print(str(exc), file=sys.stderr)
        return 2


if __name__ == '__main__':
    raise SystemExit(main())
