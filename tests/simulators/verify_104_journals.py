#!/usr/bin/env python3
"""Fail-closed offline receive audit. Not a full product capacity acceptance gate."""
import argparse
import collections
import contextlib
import json
import math
import pathlib
import sqlite3
import tempfile
import zlib


def journal_lines(path):
    path = pathlib.Path(path)
    parts = []
    for candidate in path.parent.glob(path.name + '.part*'):
        suffix = candidate.name[len(path.name)+5:]
        if len(parts)>=63 or len(suffix)!=3 or not suffix.isdigit() or not 1<=int(suffix)<=63:
            raise ValueError('Invalid bounded journal part set')
        parts.append(int(suffix))
    if sorted(parts) != list(range(1, len(parts)+1)):
        raise ValueError('Journal part gap')
    for index in range(len(parts)+1):
        part = path if not index else path.with_name(path.name + f'.part{index:03d}')
        yield from journal_file_lines(part)


def journal_file_lines(path):
    if pathlib.Path(path).stat().st_size > 512 * 1024 * 1024:
        raise ValueError('Measurement file exceeds bound')
    with pathlib.Path(path).open('rb') as stream:
        if stream.read(7) != b'104JZ1\n':
            stream.seek(0)
            while True:
                line = stream.readline(16385)
                if not line:
                    break
                if len(line)>16384:
                    raise ValueError('Measurement row exceeds bound')
                yield line
            return
        while True:
            size_bytes = stream.read(4)
            if not size_bytes:
                return
            if len(size_bytes)!=4:
                raise ValueError('Truncated compressed block size')
            size = int.from_bytes(size_bytes, 'big')
            if not 4 <= size <= 131072:
                raise ValueError('Compressed block exceeds bound')
            block = stream.read(size)
            if len(block)!=size:
                raise ValueError('Truncated compressed block')
            expected = int.from_bytes(block[:4], 'big')
            if not 1 <= expected <= 81920:
                raise ValueError('Expanded block exceeds bound')
            decoder = zlib.decompressobj()
            try:
                raw = decoder.decompress(block[4:], expected+1)
            except zlib.error as error:
                raise ValueError('Compressed block integrity failure') from error
            if len(raw)!=expected or not decoder.eof or decoder.unused_data or decoder.unconsumed_tail:
                raise ValueError('Compressed block integrity failure')
            if not raw.endswith(b'\n'):
                raise ValueError('Incomplete compressed row')
            for line in raw.splitlines(keepends=True):
                if len(line)>16384:
                    raise ValueError('Measurement row exceeds bound')
                yield line


def records(path, role):
    with contextlib.closing(journal_lines(path)) as stream:
        first = next(stream, None)
        if first is None:
            raise ValueError('Empty measurement journal')
        header = json.loads(first)
        if (header.get('schemaVersion') != 1 or header.get('role') != role
                or header.get('clock') != 'linux-steady-nanoseconds' or not header.get('bootId')):
            raise ValueError('Invalid measurement header')
        yield header
        ended = False
        for line in stream:
            if ended:
                raise ValueError('Records after journal end')
            row = json.loads(line)
            if row.get('kind') == 'end':
                if row.get('success') is not True:
                    raise ValueError('Unsuccessful journal end')
                ended = True
            yield row
        if not ended:
            raise ValueError('Incomplete journal')


def percentile(hist):
    target, cumulative = math.ceil(sum(hist.values()) * .99), 0
    for bucket, size in sorted(hist.items()):
        cumulative += size
        if cumulative >= target:
            return bucket
    return None


def audit(source, receivers, channels, points, report, gateway=None):
    if not receivers or not 1 <= channels <= 80 or not 1 <= points <= 100000 or points % channels:
        raise ValueError('Expected receivers and an equally partitioned point set')
    failures = []
    with tempfile.TemporaryDirectory(prefix='iec104-audit-') as tmp:
        db = sqlite3.connect(str(pathlib.Path(tmp) / 'events.sqlite'))
        db.execute('CREATE TABLE events(ioa INTEGER, ordinal INTEGER, value REAL, type INTEGER, quality INTEGER, '
                   'planned INTEGER, submitted INTEGER, stage TEXT, inbound INTEGER, outbound INTEGER, PRIMARY KEY(ioa,ordinal)) WITHOUT ROWID')
        count = collections.Counter()
        pending = {}
        send_completion_delay, send_completion_lateness = collections.Counter(), collections.Counter()
        source_stream = records(source, 'source')
        header = next(source_stream)
        for row in source_stream:
            if row['kind'] == 'submission':
                key = (row['channel'], row['requestId'])
                if row['requestId'] == '0' or key in pending:
                    raise ValueError('Rejected or repeated source request')
                if not 0 <= row['channel'] < channels or not 1 <= row['ioa'] <= points // channels:
                    raise ValueError('Source address outside declared profile')
                ioa = row['channel'] * (points // channels) + row['ioa']
                count[ioa] += 1
                planned, sent = int(row['plannedNs']), int(row['submittedNs'])
                if sent < planned:
                    failures.append('source_sent_before_planned_time')
                db.execute('INSERT INTO events VALUES(?,?,?,?,?,?,?,?,?,?)',
                           (ioa, count[ioa], row['value'], row['typeId'], row['quality'], planned, sent, row['stage'], None, None))
                pending[key] = (sent, planned)
                if len(pending) > 65536:
                    raise ValueError('Source pending journal exceeds budget')
            elif row['kind'] == 'completion':
                key = (row['channel'], row['requestId'])
                if key not in pending or row['success'] is not True:
                    raise ValueError('Unmatched or failed local protocol completion')
                sent, planned = pending.pop(key)
                if 'recordedNs' in row:
                    completed = int(row['recordedNs'])
                    if completed < sent:
                        raise ValueError('Source send completion precedes submission')
                    send_completion_delay[min((completed-sent+999999)//1000000,60001)] += 1
                    send_completion_lateness[min((completed-planned+999999)//1000000,60001)] += 1
        if pending or not count:
            raise ValueError('Pending or empty source evidence')
        burst_end = db.execute("SELECT MAX(planned) FROM events WHERE stage='burst'").fetchone()[0]
        burst_count = db.execute("SELECT COUNT(*) FROM events WHERE stage='burst'").fetchone()[0]
        db.commit()
        # Callback observation follows local protocol submission. It is an
        # upper bound on send time, not an exact wire-capture timestamp.
        pipeline = dict(sourceSubmitToSendCallbackP99Ms=percentile(send_completion_delay),
                        sourcePlannedToSendCallbackP99UpperBoundMs=percentile(send_completion_lateness))
        if gateway is not None:
            gateway_stream = records(gateway, 'gateway')
            if next(gateway_stream)['bootId'] != header['bootId']:
                raise ValueError('Gateway clock is not from the same boot')
            incoming, outgoing = collections.Counter(), collections.Counter()
            for row in gateway_stream:
                if row['kind'] == 'input' and row.get('cause') == 3:
                    channel = int(row['channel'].removeprefix('input-'))
                    ioa = channel * (points // channels) + row['ioa']
                    if not 0 <= channel < channels or not 1 <= row['ioa'] <= points // channels:
                        raise ValueError('Gateway input outside declared profile')
                    incoming[ioa] += 1
                    expected = db.execute('SELECT value,type FROM events WHERE ioa=? AND ordinal=?',
                                          (ioa, incoming[ioa])).fetchone()
                    if not expected or tuple(expected) != (row['value'], row['typeId']):
                        failures.append('gateway_input_value_type_or_order')
                    db.execute('UPDATE events SET inbound=? WHERE ioa=? AND ordinal=?',
                               (int(row['recordedNs']), ioa, incoming[ioa]))
                elif row['kind'] == 'output-progress' and row.get('load') and row['stage'] == 1:
                    ioa = int(row['binding'].removeprefix('target-'))
                    if not 1 <= ioa <= points:
                        raise ValueError('Gateway output outside declared profile')
                    outgoing[ioa] += 1
                    db.execute('UPDATE events SET outbound=? WHERE ioa=? AND ordinal=?',
                               (int(row['recordedNs']), ioa, outgoing[ioa]))
            if incoming != count or outgoing != count:
                failures.append('gateway_stage_missing_or_extra')
            source_latency, input_latency, processing_latency = (collections.Counter() for _ in range(3))
            for planned, sent, inbound, outbound in db.execute('SELECT planned,submitted,inbound,outbound FROM events'):
                source_latency[min((sent-planned+999999)//1000000, 60001)] += 1
                if inbound is None or outbound is None or inbound<sent or outbound<inbound:
                    failures.append('gateway_timestamp_order')
                    continue
                input_latency[min((inbound-sent+999999)//1000000, 60001)] += 1
                processing_latency[min((outbound-inbound+999999)//1000000, 60001)] += 1
            pipeline.update(sourceLatenessP99Ms=percentile(source_latency),
                            sourceToInputP99Ms=percentile(input_latency), inputToSubmitP99Ms=percentile(processing_latency))
            db.commit()
        results = []
        for receiver in receivers:
            stream = records(receiver, 'receiver')
            if next(stream)['bootId'] != header['bootId']:
                raise ValueError('Monotonic clocks are not from the same boot')
            observed = collections.Counter()
            latest = {}
            hist = collections.Counter()
            violations = 0
            submit_latency = collections.Counter()
            last_burst_received = None
            burst_matched = 0
            for row in stream:
                if row['kind'] == 'sample' and row['cause'] in (3, 20):
                    latest[row['ioa']] = (row['value'], row['typeId'], row['quality'])
                if row['kind'] != 'sample' or row['cause'] != 3:
                    continue
                ioa = row['ioa']
                if not isinstance(ioa, int) or not 1 <= ioa <= points:
                    raise ValueError('Receiver address outside declared profile')
                observed[ioa] += 1
                expected = db.execute('SELECT value,type,quality,planned,submitted,stage,inbound,outbound FROM events '
                                      'WHERE ioa=? AND ordinal=?', (ioa, observed[ioa])).fetchone()
                if (not expected or row['value'] != expected[0] or row['typeId'] != expected[1]
                        or row['quality'] != expected[2] or not row['qualityPresent']
                        or row['test'] or row['negative'] or row['sourceTimeRaw']):
                    violations += 1
                    continue
                received = int(row['receivedNs'])
                if received < expected[4]:
                    violations += 1
                    continue
                if expected[5] == 'burst':
                    last_burst_received = max(last_burst_received or received, received)
                    burst_matched += 1
                if gateway is not None:
                    if expected[7] is None or received<expected[7]:
                        violations += 1
                    else:
                        submit_latency[min((received-expected[7]+999999)//1000000,60001)] += 1
                if expected[5] == 'steady':
                    # Ceiling buckets avoid understating percentile latency.
                    ms = (received - expected[4] + 999999) // 1000000
                    hist[min(ms, 60001)] += 1
            total = sum(hist.values())
            target, cumulative, p99 = math.ceil(total * .99), 0, None
            for bucket, size in sorted(hist.items()):
                cumulative += size
                if cumulative >= target:
                    p99 = bucket
                    break
            missing = sum(max(0, n - observed[ioa]) for ioa, n in count.items())
            extra = sum(max(0, n - count[ioa]) for ioa, n in observed.items())
            for ioa, ordinal in count.items():
                final = db.execute('SELECT value,type,quality FROM events WHERE ioa=? AND ordinal=?',
                                   (ioa, ordinal)).fetchone()
                if latest.get(ioa) != tuple(final):
                    violations += 1
            burst_drain_ms = (max(0, (last_burst_received-burst_end+999999)//1000000)
                              if burst_end is not None and last_burst_received is not None else None)
            burst_passed = burst_end is None or (burst_matched==burst_count and burst_drain_ms is not None and burst_drain_ms <= 30000)
            passed = not (missing or extra or violations) and p99 is not None and p99 <= 100 and burst_passed
            results.append(dict(path=str(receiver), missing=missing, extra=extra, violations=violations,
                                steadySamples=total, p99CeilingMs=p99, submitToReceiveP99Ms=percentile(submit_latency),
                                burstDrainAfterOfferedEndMs=burst_drain_ms, burstDrainPassed=burst_passed, passed=passed))
        result = dict(schemaVersion=1, kind='iec104-receive-audit', systemAcceptance=False,
                      sourceEvents=sum(count.values()), pipeline=pipeline, failures=sorted(set(failures)), receivers=results,
                      passed=not failures and all(r['passed'] for r in results))
        with pathlib.Path(report).open('x', encoding='utf-8') as stream:
            json.dump(result, stream, indent=2)
        db.close()
        return result


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--source', required=True)
    parser.add_argument('--receiver', action='append', required=True)
    parser.add_argument('--channels', type=int, required=True)
    parser.add_argument('--points', type=int, required=True)
    parser.add_argument('--report', required=True)
    parser.add_argument('--gateway')
    options = parser.parse_args()
    raise SystemExit(0 if audit(options.source, options.receiver, options.channels, options.points,
                               options.report, gateway=options.gateway)['passed'] else 1)
