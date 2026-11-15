#!/usr/bin/env python3
"""Serial, fail-closed 104 probe matrix. Never certifies the managed product."""
import argparse
import hashlib
import json
import os
import pathlib
import platform
import signal
import subprocess
import sys
import time


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--bin-dir', required=True, type=pathlib.Path)
    parser.add_argument('--output', required=True, type=pathlib.Path)
    parser.add_argument('--include-72h', action='store_true')
    options = parser.parse_args()
    root = options.output.resolve()
    root.mkdir(parents=True, exist_ok=False)
    binaries = options.bin_dir.resolve()
    names = ['powercomm_104_open_loop', 'powercomm-104-receiver', 'powercomm_104_gateway_probe']
    hashes = {name: hashlib.sha256((binaries/name).read_bytes()).hexdigest() for name in names}
    phases = [dict(name=f'{points}-{profile}-30min', points=points, profile=profile, duration=1800000,
                   stability=False) for points in (20000, 60000) for profile in ('analog-heavy', 'status-heavy')]
    phases.append(dict(name='60000-mixed-2h', points=60000, profile='analog-heavy', duration=7200000,
                       stability=False))
    if options.include_72h:
        phases.append(dict(name='60000-stability-72h', points=60000, profile='status-heavy', duration=259200000,
                           stability=True))
    state = dict(schemaVersion=1, scope='framework-runtime-probe-matrix', systemAcceptance=False,
                 startedUtc=time.strftime('%Y-%m-%dT%H:%M:%SZ', time.gmtime()),
                 hardware=dict(platform=platform.uname()._asdict(), affinity=sorted(os.sched_getaffinity(0)),
                               cpu=pathlib.Path('/proc/cpuinfo').read_text().split('\n\n')[0],
                               memory=pathlib.Path('/proc/meminfo').read_text()),
                 binarySha256=hashes, phases=phases, completed=[], status='running')
    child = None
    interrupted = False

    def save():
        temporary = root/'suite-status.new'
        temporary.write_text(json.dumps(state, indent=2)+'\n')
        temporary.replace(root/'suite-status.json')

    def stop(signum, frame):
        nonlocal interrupted
        interrupted = True
        if child is not None and child.poll() is None:
            child.send_signal(signal.SIGTERM)

    signal.signal(signal.SIGTERM, stop)
    signal.signal(signal.SIGINT, stop)
    save()
    for phase in phases:
        if interrupted:
            break
        # Reject replacing a measured binary midway through the suite.
        if any(hashlib.sha256((binaries/name).read_bytes()).hexdigest()!=hashes[name] for name in names):
            state.update(status='failed', failure='Measured binaries changed')
            save()
            return 1
        state.update(currentPhase=phase['name'])
        save()
        command = [sys.executable, str(pathlib.Path(__file__).with_name('run_104_probe.py')),
                   '--bin-dir', str(binaries), '--output', str(root/phase['name']),
                   '--channels', '80', '--points', str(phase['points']), '--profile', phase['profile'],
                   '--port-base', '37000', '--output-port', '37100', '--rate', '6000',
                   '--warmup-ms', '120000', '--duration-ms', str(phase['duration']),
                   '--burst-ms', '10000', '--burst-rate', '18000', '--recovery-ms', '30000',
                   '--gi-rounds', '10', '--gi-during-load', '--batch-input', '1', '--batch-output', '1',
                   '--compressed-journals', '--settle-ms', '60000']
        if phase['stability']:
            command.append('--stability-only')
        with (root/(phase['name']+'.log')).open('xb') as log:
            child = subprocess.Popen(command, stdout=log, stderr=subprocess.STDOUT)
            code = child.wait()
        result_file = root/phase['name']/'result.json'
        result = json.loads(result_file.read_text()) if result_file.exists() else {}
        state['completed'].append(dict(name=phase['name'], exitCode=code, passed=result.get('passed') is True,
                                       result=str(result_file)))
        if code or result.get('passed') is not True:
            state.update(status='interrupted' if interrupted else 'failed')
            save()
            return 1
        save()
    state.update(status='interrupted' if interrupted else 'probe-matrix-completed')
    save()
    return 1 if interrupted else 0


if __name__ == '__main__':
    raise SystemExit(main())
