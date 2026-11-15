#!/usr/bin/env python3
"""Isolated multi-process 104 probe; does not certify the managed product or long stability."""
import argparse
import json
import os
import pathlib
import signal
import socket
import subprocess
import time
from verify_104_journals import audit


def read(path):
    try:
        return json.loads(path.read_text())
    except (FileNotFoundError, json.JSONDecodeError):
        return {}


def wait_for(predicate, processes, seconds, tick=lambda: None):
    deadline = time.monotonic() + seconds
    while time.monotonic() < deadline:
        tick()
        if predicate():
            return
        if any(p.poll() is not None for p in processes):
            raise RuntimeError('Process exited before requested milestone')
        time.sleep(.05)
    raise TimeoutError('Milestone timed out')


def run(options):
    out = options.output.resolve()
    out.mkdir(parents=True, exist_ok=False)
    binaries = options.bin_dir.resolve()
    processes, files = [], []
    environment = dict(os.environ, POWERCOMM_IEC104_BATCH_INPUT=str(options.batch_input),
                       POWERCOMM_IEC104_BATCH_OUTPUT=str(options.batch_output),
                       QT_LOGGING_RULES='powercomm.comm.packet.*=false')
    failure = ''
    gateway_before_stop = {}
    gi_round_start_skew_ms = []
    names = {}
    resource_file = (out / 'resources.jsonl').open('x', encoding='utf-8')
    files.append(resource_file)
    last_sample = 0
    after_load = False
    resource_summary = {}
    def sample_resources():
        nonlocal last_sample
        now = time.monotonic()
        if now-last_sample < 1:
            return
        last_sample = now
        for process in processes:
            if process.poll() is not None:
                continue
            try:
                raw = pathlib.Path('/proc', str(process.pid), 'stat').read_text()
                fields = raw[raw.rfind(')')+2:].split()
                cpu = (int(fields[11])+int(fields[12])) / os.sysconf('SC_CLK_TCK')
                rss = int(fields[21]) * os.sysconf('SC_PAGE_SIZE')
            except (OSError, ValueError, IndexError):
                continue
            name = names[process.pid]
            previous = resource_summary.get(name)
            if previous is None:
                previous = dict(firstCpuSeconds=cpu, firstTime=now, peakRssBytes=rss, firstRssBytes=rss)
                resource_summary[name] = previous
            previous.update(lastCpuSeconds=cpu, lastTime=now, lastRssBytes=rss,
                            peakRssBytes=max(rss, previous['peakRssBytes']))
            if after_load:
                previous.setdefault('quietFirstRssBytes', rss)
                previous['quietLastRssBytes'] = rss
            resource_file.write(json.dumps(dict(monotonicSeconds=now, process=name, pid=process.pid,
                                                cpuSeconds=cpu, rssBytes=rss)) + '\n')
        resource_file.flush()
        queues = read(out / 'gateway.json')
        if queues:
            resource_file.write(json.dumps(dict(kind='queues', monotonicSeconds=now,
                inputPending=queues.get('inputPending'), outputPending=queues.get('outputPending'),
                outputBatch=queues.get('outputBatch'))) + '\n')
    def start(name, exe, arguments):
        if options.stability_only:
            arguments = list(arguments)
            index = arguments.index('--journal')
            del arguments[index:index+2]
        elif options.compressed_journals:
            arguments = [*arguments, '--journal-zlib']
        log = (out / (name + '.log')).open('wb')
        files.append(log)
        process = subprocess.Popen([str(binaries / exe), *map(str, arguments)], stdout=log,
                                   stderr=subprocess.STDOUT, env=environment)
        processes.append(process)
        names[process.pid] = name
        return process
    try:
        # Verify the entire range before starting; a later race is still a real failure.
        held = []
        try:
            for port in [*range(options.port_base, options.port_base + options.channels), options.output_port]:
                sock = socket.socket()
                held.append(sock)
                sock.bind(('127.0.0.1', port))
        finally:
            for sock in held:
                sock.close()
        source = start('source', 'powercomm_104_open_loop', ['--channels', options.channels,
            '--points', options.points, '--port-base', options.port_base, '--period-ms', options.period_ms,
            '--duration-ms', options.duration_ms, '--profile', options.profile, '--rate', options.rate,
            '--warmup-ms', options.warmup_ms, '--burst-duration-ms', options.burst_ms,
            '--burst-rate', options.burst_rate, '--recovery-ms', options.recovery_ms, '--startup-timeout-ms', '300000',
            '--hold-after-load', '--start-gate', out / 'start', '--output', out / 'source.json', '--journal', out / 'source.jsonl'])
        gateway = start('gateway', 'powercomm_104_gateway_probe', ['--channels', options.channels,
            '--points', options.points, '--port-base', options.port_base, '--output-port', options.output_port,
            '--profile', options.profile, '--start-gate', out / 'start',
            '--status', out / 'gateway.json', '--journal', out / 'gateway.jsonl'])
        wait_for(lambda: read(out / 'gateway.json').get('ready'), [source, gateway], 300, sample_resources)
        receivers = [start('receiver-' + str(i), 'powercomm-104-receiver', ['--port', options.output_port,
            '--state-dir', out / ('receiver-' + str(i)), '--journal', out / ('receiver-' + str(i) + '.jsonl'),
            '--gi-rounds', options.gi_rounds, '--gi-budget-ms', '10000', '--expected-points', options.points,
            '--gi-command-file', out / ('gi-command-' + str(i)), '--gi-command-only'])
            for i in range(3)]
        def interrogated(round_number):
            measurements = [read(out / ('receiver-' + str(i)) / 'status.json').get('giMeasurement', {}) for i in range(3)]
            if any(any(not a['passed'] for a in m.get('attempts', [])) for m in measurements):
                raise RuntimeError('Single-attempt GI failed; load was not started')
            return all(len(m.get('attempts', [])) == round_number and not m.get('pending') for m in measurements)
        wait_for(lambda: all(int(read(out / ('receiver-' + str(i)) / 'status.json').get('connections', 0)) == 1
                             for i in range(3)), processes, 10, sample_resources)
        # A round starts only when every client completed the preceding round.
        for round_number in range(1, options.gi_rounds + 1):
            for i in range(3):
                command = out / ('gi-command-' + str(i))
                temporary = command.with_suffix('.new')
                temporary.write_text(str(round_number))
                temporary.replace(command)
            wait_for(lambda: interrogated(round_number), processes, 12, sample_resources)
            starts = [int(read(out / ('receiver-' + str(i)) / 'status.json')['giMeasurement']['attempts'][-1]['startedNs'])
                      for i in range(3)]
            gi_round_start_skew_ms.append((max(starts)-min(starts))/1000000)
        (out / 'start').touch(exist_ok=False)
        if options.gi_during_load:
            for i in range(3):
                command = out / ('gi-command-' + str(i))
                temporary = command.with_suffix('.new')
                temporary.write_text(str(options.gi_rounds + 1))
                temporary.replace(command)
        wait_for(lambda: read(out / 'source.json').get('complete'), processes, (options.duration_ms+options.warmup_ms+options.burst_ms+options.recovery_ms) / 1000 + 90, sample_resources)
        source_state = read(out / 'source.json')
        if source_state.get('failure'):
            raise RuntimeError('Source could not sustain the offered schedule')
        for i in range(3):
            measurement = read(out / ('receiver-' + str(i)) / 'status.json')['giMeasurement']
            if any(not attempt['passed'] for attempt in measurement['attempts']):
                raise RuntimeError('Measured GI failed during load')
        expected = sum(int(stage['planned']) for stage in source_state['stages']) + options.points * (options.gi_rounds + int(options.gi_during_load))
        wait_for(lambda: all(int(read(out / ('receiver-' + str(i)) / 'status.json').get('samplesReceived', 0))
                             >= expected for i in range(3)), [gateway, *receivers], 30, sample_resources)
        after_load = True
        quiet_start = time.monotonic()
        wait_for(lambda: time.monotonic()-quiet_start >= options.settle_ms/1000,
                 processes, options.settle_ms/1000+5, sample_resources)
    except (RuntimeError, TimeoutError, subprocess.TimeoutExpired, OSError, KeyboardInterrupt) as error:
        failure = str(error) or 'Probe interrupted'
    finally:
        gateway_before_stop = read(out / 'gateway.json')
        (out / 'gateway-before-stop.json').write_text(json.dumps(gateway_before_stop, indent=2))
        # Keep final receive journals complete before auditing them.
        for process in reversed(processes):
            if process.poll() is None:
                process.send_signal(signal.SIGTERM)
                try:
                    process.wait(timeout=10)
                except subprocess.TimeoutExpired:
                    process.kill()
                    process.wait()
        for stream in files:
            stream.close()
    verification = None
    if (out / 'source.jsonl').exists():
        try:
            verification = audit(out / 'source.jsonl', [out / ('receiver-' + str(i) + '.jsonl') for i in range(3)],
                                 options.channels, options.points, out / 'receive-audit.json', gateway=out / 'gateway.jsonl')
        except (ValueError, OSError, StopIteration) as error:
            failure = (failure + '; ' if failure else '') + 'Evidence rejected: ' + str(error)
    stability = None
    if options.stability_only:
        source_state = read(out / 'source.json')
        expected_changes = sum(int(stage['planned']) for stage in source_state.get('stages', []))
        expected = expected_changes + options.points * (options.gi_rounds + int(options.gi_during_load))
        observed = [int(read(out / ('receiver-' + str(i)) / 'status.json').get('samplesReceived', 0)) for i in range(3)]
        gateway_state = gateway_before_stop
        stability = dict(eventAuditPerformed=False, expectedChanges=expected_changes,
                         expectedTotalPerClient=expected, observedTotalPerClient=observed,
                         passed=bool(source_state.get('complete')) and not source_state.get('failure')
                             and expected_changes>0 and all(count==expected for count in observed)
                             and gateway_state.get('inputOverflows')=='0'
                             and gateway_state.get('inputDiscarded')=='0'
                             and gateway_state.get('inputPending')==0
                             and gateway_state.get('outputBatch',{}).get('queueDisconnects')=='0')
    result = dict(schemaVersion=1, scope='framework-runtime-probe', systemAcceptance=False,
                  stability=stability, eventAuditPerformed=verification is not None,
                  gatewayBeforeStop=gateway_before_stop,
                  parameters={k: str(v) if isinstance(v, pathlib.Path) else v for k, v in vars(options).items()},
                  failure=failure, giRoundStartSkewMs=gi_round_start_skew_ms, receiveAudit=verification, resources=resource_summary,
                  passed=not failure and (stability['passed'] if stability is not None else verification is not None and verification['passed']))
    (out / 'result.json').write_text(json.dumps(result, indent=2))
    return result


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--bin-dir', type=pathlib.Path, required=True)
    parser.add_argument('--output', type=pathlib.Path, required=True)
    parser.add_argument('--channels', type=int, default=80)
    parser.add_argument('--points', type=int, default=60000)
    parser.add_argument('--port-base', type=int, default=30000)
    parser.add_argument('--output-port', type=int, default=31000)
    parser.add_argument('--period-ms', type=int, default=10000)
    parser.add_argument('--gi-during-load', action='store_true')
    parser.add_argument('--stability-only', action='store_true',
                        help='Count/queue/resource stability only; explicitly disables per-event evidence audit')
    parser.add_argument('--settle-ms', type=int, default=0)
    parser.add_argument('--compressed-journals', action='store_true')
    parser.add_argument('--profile', choices=['analog','analog-heavy','status-heavy'], default='analog')
    parser.add_argument('--rate', type=int, default=0)
    parser.add_argument('--warmup-ms', type=int, default=0)
    parser.add_argument('--burst-ms', type=int, default=0)
    parser.add_argument('--burst-rate', type=int, default=0)
    parser.add_argument('--recovery-ms', type=int, default=0)
    parser.add_argument('--duration-ms', type=int, default=10000)
    parser.add_argument('--gi-rounds', type=int, default=10)
    parser.add_argument('--batch-output', type=int, choices=[0, 1], default=0)
    parser.add_argument('--batch-input', type=int, choices=[0, 1], default=0)
    options = parser.parse_args()
    def interrupted(signum, frame):
        raise KeyboardInterrupt('Probe terminated')
    signal.signal(signal.SIGTERM, interrupted)
    if not (1 <= options.channels <= 80 and 1 <= options.points <= 100000 and options.points % options.channels == 0
            and 1024 <= options.port_base <= 65535 - options.channels and 1024 <= options.output_port <= 65535
            and not options.port_base <= options.output_port < options.port_base + options.channels
            and 1000 <= options.period_ms <= 60000 and 1000 <= options.duration_ms <= 259200000
            and 0 <= options.settle_ms <= 300000 and 1 <= options.gi_rounds <= 100 and 0 <= options.rate <= 1000000
            and 0 <= options.warmup_ms <= 14400000 and 0 <= options.burst_ms <= 300000
            and 0 <= options.burst_rate <= 1000000 and bool(options.burst_ms)==bool(options.burst_rate)
            and 0 <= options.recovery_ms <= 300000 and (not options.recovery_ms or options.burst_ms)):
        parser.error('Invalid bounded probe configuration')
    raise SystemExit(0 if run(options)['passed'] else 1)
