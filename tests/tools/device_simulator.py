#!/usr/bin/env python3
"""Local development device sources: init/start/status/scenario/set/clear/stop (Linux supervisor)."""
import argparse
import contextlib
import csv
import fcntl
import json
import math
import os
from pathlib import Path
import shutil
import signal
import subprocess
import sys
import tempfile
import time

REPO = Path(__file__).resolve().parents[2]
EXAMPLES = REPO / 'tests/simulators/examples'


def read_json(path, maximum=4 * 1024 * 1024):
    if path.stat().st_size > maximum:
        raise RuntimeError(f'File exceeds {maximum} bytes: {path.name}')
    return json.loads(path.read_text(encoding='utf-8'))


def write_json(path, value):
    descriptor, temporary = tempfile.mkstemp(prefix='.' + path.name, dir=path.parent)
    try:
        with os.fdopen(descriptor, 'w', encoding='utf-8') as stream:
            json.dump(value, stream, ensure_ascii=False, indent=2, allow_nan=False)
            stream.write('\n')
            stream.flush()
            os.fsync(stream.fileno())
        os.replace(temporary, path)
    finally:
        with contextlib.suppress(FileNotFoundError):
            os.unlink(temporary)


@contextlib.contextmanager
def controller_lock(directory):
    directory.mkdir(parents=True, exist_ok=True, mode=0o700)
    with (directory / 'controller.lock').open('a') as stream:
        fcntl.flock(stream, fcntl.LOCK_EX | fcntl.LOCK_NB)
        yield


def process_identity(pid):
    try:
        text = Path(f'/proc/{pid}/stat').read_text()
        fields = text[text.rfind(')') + 2:].split()
        if fields[0] == 'Z':
            return None
        return fields[19]
    except (OSError, IndexError):
        return None


def running_record(directory):
    try:
        record = read_json(directory / 'process.json', 16384)
        pid = int(record['pid'])
        if pid <= 1 or process_identity(pid) != record['startTicks']:
            return None
        command = Path(f'/proc/{pid}/cmdline').read_bytes().split(b'\0')
        if not command or os.fsdecode(command[0]) != record['executable']:
            return None
        if os.fsencode(str(directory)) not in command:
            return None
        return record
    except (OSError, ValueError, KeyError, TypeError):
        return None


def initialize(args):
    if not args.executable.is_file():
        raise RuntimeError('Build powercomm_device_simulator before initializing')
    if args.config.exists():
        raise RuntimeError('Configuration already exists; edit it explicitly or use another --state-dir')
    config = read_json(EXAMPLES / 'config.json')
    if args.six_modules:
        source = "import {catalog} from './tests/tools/auxiliary-demo/catalog.mjs';process.stdout.write(JSON.stringify(catalog()));"
        catalog = json.loads(subprocess.check_output(['node', '--input-type=module', '-e', source], cwd=REPO, text=True, timeout=15))
        alarms = {'f3.alarm', 's1.timeout', 'sf6.concentration', 't2.temperature', 'l3.fault', 'level1.level'}
        devices = []
        for index, module in enumerate(catalog['modules']):
            points = []
            for original in catalog['points']:
                if original['channelId'] != 'aux-' + module:
                    continue
                point = dict(id=original['sourcePointId'], name=original['name'],
                             kind='real' if original['type'] == 'analog' else 'singlePoint',
                             value=original['value'], ioa=original['ioa'], typeId=original['typeId'], intervalMs=2000)
                if original['sourcePointId'] in alarms:
                    point['alarmValue'] = original['alarmValue']
                if original.get('amplitude', 0):
                    point['waveform'] = dict(type='sine', amplitude=original['amplitude'], periodMs=120000)
                points.append(point)
            devices.append(dict(id='aux-' + module, protocol='iec104', listenAddress='127.0.0.1',
                                port=24041 + index, commonAddress=1, sendIntervalMs=100, points=points))
        config['devices'] = devices + [config['devices'][1]]
    args.config.parent.mkdir(parents=True, exist_ok=True, mode=0o700)
    model = args.config.parent / 'auxiliary.scd'
    if model.exists():
        raise RuntimeError('auxiliary.scd already exists; refusing to overwrite it')
    shutil.copyfile(EXAMPLES / 'auxiliary.scd', model)
    write_json(args.config, config)
    subprocess.run([str(args.executable), '--config', str(args.config), '--check-config'], check=True, timeout=15)
    subprocess.run([str(args.executable), '--config', str(args.config), '--export-forward', str(args.state_dir / 'forward-project.json')], check=True, timeout=15)
    fields = ['sourcePointId', 'name', 'type', 'channelId', 'protocol', 'remoteAddress', 'remotePort',
              'commonAddress', 'ioa', 'typeId', 'domain', 'reference', 'qualityReference', 'timeReference']
    with (args.state_dir / 'points.csv').open('w', encoding='utf-8-sig', newline='') as stream:
        writer = csv.DictWriter(stream, fieldnames=fields)
        writer.writeheader()
        for device in config['devices']:
            for point in device['points']:
                kind = {'singlePoint': 'single_point', 'doublePoint': 'double_point', 'real': 'analog', 'integer': 'integer'}[point['kind']]
                writer.writerow(dict(sourcePointId=point['id'], name=point.get('name', point['id']), type=kind,
                    channelId=device['id'], protocol=device['protocol'], remoteAddress=device['listenAddress'], remotePort=device['port'],
                    commonAddress=device.get('commonAddress', ''), domain=device.get('domain', ''),
                    **{key: point.get(key, '') for key in ['ioa', 'typeId', 'reference', 'qualityReference', 'timeReference']}))
    print(f'Created {args.config}, points.csv and forward-project.json')


def start(args):
    existing = running_record(args.state_dir)
    if existing:
        if existing['config'] != str(args.config):
            raise RuntimeError('This state directory is running another configuration; stop it explicitly first')
        print('Simulator is already running')
        return
    subprocess.run([str(args.executable), '--config', str(args.config), '--check-config'], check=True, timeout=15)
    process = subprocess.Popen([str(args.executable), '--config', str(args.config), '--state-dir', str(args.state_dir)],
                               stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, start_new_session=True)
    ticks = process_identity(process.pid)
    if ticks is None:
        process.wait(timeout=5)
        raise RuntimeError('Simulator exited before process registration')
    write_json(args.state_dir / 'process.json', dict(pid=process.pid, startTicks=ticks,
               executable=str(args.executable), config=str(args.config)))
    deadline = time.monotonic() + 30
    while time.monotonic() < deadline:
        if process.poll() is not None:
            raise RuntimeError(f'Simulator exited ({process.returncode}); inspect status.json and simulator.log')
        try:
            status = read_json(args.state_dir / 'status.json')
            if str(status['pid']) == str(process.pid) and status.get('ready'):
                print(f'Simulator ready, PID {process.pid}; status: {args.state_dir / "status.json"}')
                return
        except (OSError, ValueError, KeyError):
            pass
        time.sleep(.1)
    process.terminate()
    try:
        process.wait(timeout=15)
    except subprocess.TimeoutExpired:
        process.kill()
        process.wait(timeout=5)
    raise RuntimeError('Simulator readiness timed out; inspect status.json and simulator.log')


def stop(args):
    record = running_record(args.state_dir)
    if not record:
        print('Simulator is stopped')
        return
    os.kill(int(record['pid']), signal.SIGTERM)
    deadline = time.monotonic() + 15
    while time.monotonic() < deadline:
        if not running_record(args.state_dir):
            print('Simulator stopped')
            return
        time.sleep(.1)
    raise RuntimeError('Simulator did not stop within 15 seconds')


def show_status(args):
    status = read_json(args.state_dir / 'status.json') if (args.state_dir / 'status.json').exists() else {'state': 'not-started'}
    record = running_record(args.state_dir)
    status['running'] = bool(record)
    if not record or str(status.get('pid')) != str(record['pid']):
        status['ready'] = False
    print(json.dumps(status, ensure_ascii=False, indent=2))


def validate_override(point, device, value):
    if point['kind'] == 'singlePoint':
        return isinstance(value, bool)
    if isinstance(value, bool) or not isinstance(value, (int, float)) or not math.isfinite(value):
        return False
    if point['kind'] == 'doublePoint' and (int(value) != value or not 0 <= value <= 3):
        return False
    if point['kind'] == 'integer' and (int(value) != value or not -2147483648 <= value <= 2147483647):
        return False
    if point['kind'] == 'real' and abs(value) > 3.4028234663852886e38:
        return False
    if device['protocol'] == 'iec104' and point['typeId'] == 9 and not -1 <= value <= 32767 / 32768:
        return False
    if device['protocol'] == 'iec104' and point['typeId'] == 11 and not -32768 <= value <= 32767:
        return False
    return True


def change_scenario(args):
    config = read_json(args.config, 2 * 1024 * 1024)
    path = args.state_dir / 'scenario.json'
    scenario = read_json(path, 256 * 1024) if path.exists() else dict(schemaVersion=1, revision=0, scenario='normal', overrides={})
    if args.command == 'scenario':
        if args.device and args.name != 'offline':
            raise RuntimeError('--device is only valid with the offline scenario')
        if not set(args.device) <= {device['id'] for device in config['devices']}:
            raise RuntimeError('Unknown device')
        scenario = dict(schemaVersion=1, revision=scenario['revision'], scenario=args.name, offlineDevices=args.device, overrides={})
    elif args.command == 'set':
        value = json.loads(args.value)
        selected = next(((point, device) for device in config['devices'] for point in device['points'] if point['id'] == args.point), None)
        if selected is None or not validate_override(*selected, value):
            raise RuntimeError('Unknown point or invalid value for its kind/protocol')
        scenario.setdefault('overrides', {})[args.point] = value
    elif args.command == 'quality':
        known = {point['id'] for device in config['devices'] for point in device['points']}
        if not set(args.points) <= known:
            raise RuntimeError('Unknown point; quality update rejected as a whole')
        selected = set(scenario.get('badQualityPoints', []))
        if args.quality == 'bad':
            selected.update(args.points)
        else:
            selected.difference_update(args.points)
        scenario['badQualityPoints'] = sorted(selected)
    elif args.point:
        scenario.setdefault('overrides', {}).pop(args.point, None)
    else:
        scenario['overrides'] = {}
    scenario['revision'] += 1
    if scenario['revision'] > 2147483647:
        raise RuntimeError('Scenario revision exhausted')
    record = running_record(args.state_dir)
    previous_rejections = int(read_json(args.state_dir / 'status.json').get('rejectedScenarios', 0)) if record else 0
    write_json(path, scenario)
    if record:
        deadline = time.monotonic() + 5
        while time.monotonic() < deadline:
            status = read_json(args.state_dir / 'status.json')
            if str(status.get('pid')) == str(record['pid']) and status.get('scenarioRevision') == scenario['revision']:
                print(f'Applied {scenario["scenario"]} revision {scenario["revision"]}; samples follow each device schedule')
                return
            if int(status.get('rejectedScenarios', 0)) > previous_rejections and status.get('lastScenarioError'):
                raise RuntimeError(status['lastScenarioError'])
            time.sleep(.1)
        raise RuntimeError('Scenario application timed out')
    print(f'Saved {scenario["scenario"]} revision {scenario["revision"]}; will apply on next start')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--state-dir', type=Path, default=REPO / 'runtime/device-simulator')
    parser.add_argument('--config', type=Path)
    parser.add_argument('--executable', type=Path, default=REPO / '.build/linux-scada/tests/simulators/powercomm-device-simulator')
    commands = parser.add_subparsers(dest='command', required=True)
    init = commands.add_parser('init'); init.add_argument('--six-modules', action='store_true')
    commands.add_parser('start'); commands.add_parser('status'); commands.add_parser('stop')
    scenario = commands.add_parser('scenario'); scenario.add_argument('name', choices=['normal', 'alarm', 'bad-quality', 'offline'])
    scenario.add_argument('--device', action='append', default=[])
    assign = commands.add_parser('set'); assign.add_argument('point'); assign.add_argument('value', help='JSON scalar, e.g. true or 28.5')
    clear = commands.add_parser('clear'); clear.add_argument('--point')
    quality = commands.add_parser('quality'); quality.add_argument('quality', choices=['good', 'bad'])
    quality.add_argument('points', nargs='+', help='Stable point IDs; only these points change quality')
    args = parser.parse_args()
    args.state_dir = args.state_dir.resolve()
    args.config = (args.config or args.state_dir / 'config.json').resolve()
    args.executable = args.executable.resolve()
    os.umask(0o077)
    with controller_lock(args.state_dir):
        if args.command == 'init': initialize(args)
        elif args.command == 'start': start(args)
        elif args.command == 'stop': stop(args)
        elif args.command == 'status': show_status(args)
        else: change_scenario(args)


if __name__ == '__main__':
    try:
        main()
    except (RuntimeError, OSError, ValueError, KeyError, subprocess.SubprocessError) as error:
        print(f'Error: {error}', file=sys.stderr)
        sys.exit(1)
