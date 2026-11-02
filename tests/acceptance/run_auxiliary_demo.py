#!/usr/bin/env python3
"""Start/stop persistent, isolated auxiliary SCADA simulations on Linux.

Only the bundled demo's private MySQL datadir is used. No system database or
field device is contacted. Credentials, certificates and queues stay in runtime/.
"""

# Explicit test support paths; no production import depends on these modules.
import sys
from pathlib import Path
_test_root = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(_test_root / "tests/support"))
sys.path.insert(0, str(_test_root / "tests/acceptance"))
import argparse
import fcntl
import hashlib
import json
import os
from pathlib import Path
import secrets
import shutil
import signal
import socket
import subprocess
import sys
import time
import urllib.request

from installed_runtime import product_environment, resolve_product_executable, validate_product_overrides

REPO = Path(__file__).resolve().parents[2]
CHILDREN = []
PROFILES = {
    'six-module': {'catalog': 'auxiliary-demo', 'readOnly': False, 'prefix': 'aux-'},
    'fire-monitoring': {'catalog': 'fire-monitoring', 'readOnly': True, 'prefix': 'fire-'},
    'counter-input': {'catalog': 'counter-input', 'readOnly': True, 'prefix': 'counter-', 'nodeSimulator': True},
    'specialized-monitoring': {'catalog': 'specialized-monitoring', 'readOnly': True, 'prefix': 'spec-'},
}
CONTROL_FLAGS = ('enabled', 'protocolEnabled', 'automaticProtocolEnabled', 'protocolReleaseEnabled')


def validate_trial(manifest, profile, credentials=None):
    policy = PROFILES[profile]
    if not isinstance(manifest, dict) or not isinstance(manifest.get('modules'), dict) or not manifest['modules']:
        raise RuntimeError('Private trial manifest or module inventory is invalid')
    if manifest.get('scenarioProfile', 'six-module') != profile:
        raise RuntimeError('Existing private trial belongs to a different scenario; use a new --state-dir')
    if policy['readOnly'] and (manifest.get('schemaVersion') != 1
            or manifest.get('purpose') != 'simulation' or manifest.get('readOnly') is not True):
        raise RuntimeError('Read-only trial requires an explicit simulation manifest')
    if credentials is not None:
        if not isinstance(credentials, dict) or any(type(credentials.get(key)) is not int or not 1 <= credentials[key] <= 65535
                for key in ('httpPort', 'mysqlPort', 'ingressPort')):
            raise RuntimeError('Private service port allocation is invalid')
        expected_origin = f'http://127.0.0.1:{credentials["httpPort"]}'
        if manifest.get('origin') != expected_origin:
            raise RuntimeError('Private manifest origin does not match its allocated loopback port')
        channels = manifest.get('channels', [])
        if not isinstance(channels, list) or any(not isinstance(c, dict) or not isinstance(c.get('module'), str)
                or type(c.get('port')) is not int for c in channels):
            raise RuntimeError('Private channel allocation is invalid')
        allocated = [credentials['httpPort'], credentials['mysqlPort'], credentials['ingressPort']] + [c['port'] for c in channels]
        if len(channels) != len(manifest['modules']) or len(set(allocated)) != len(allocated) or {c['module'] for c in channels} != set(manifest['modules']):
            raise RuntimeError('Private channel allocation is incomplete or duplicated')
        for channel in channels:
            module = channel['module']
            expected_id = 'fire-104' if profile == 'fire-monitoring' else policy['prefix'] + module
            if module not in manifest['modules'] or channel.get('channelId') != expected_id or not 1024 <= channel['port'] <= 65535:
                raise RuntimeError('Private channel identity or loopback port is invalid')


def check_existing_trial(root, profile):
    if (root / 'manifest.json').exists():
        manifest = json.loads((root / 'manifest.json').read_text())
        credentials = json.loads((root / 'secrets.json').read_text())
        validate_trial(manifest, profile, credentials)
        if PROFILES[profile]['readOnly']:
            if (root / 'server.json').exists():
                control = json.loads((root / 'server.json').read_text()).get('control', {})
                if any(control.get(flag, False) is not False for flag in CONTROL_FLAGS):
                    raise RuntimeError('Existing read-only trial has an enabled control option; refusing to start')
            forward = root / 'forward'
            if forward.exists() and any('simulation' in p.name or 'protocol' in p.name for p in forward.iterdir()):
                raise RuntimeError('Existing read-only trial contains a control journal')
    elif (root / 'secrets.json').exists():
        raise RuntimeError('Incomplete prior trial initialization; retain evidence and use a new --state-dir')


def write_json(path, value):
    temporary = path.with_suffix('.tmp')
    temporary.write_text(json.dumps(value, ensure_ascii=False, indent=2) + '\n')
    temporary.chmod(0o600)
    temporary.replace(path)


def port():
    with socket.socket() as handle:
        handle.bind(('127.0.0.1', 0))
        return handle.getsockname()[1]


def allocate_port(allocated, preferred=0):
    selected = preferred or port()
    while selected in allocated:
        selected = port()
    allocated.add(selected)
    return selected


def live(root):
    try:
        # The held lock is the authority; PID reuse must not authorize a signal.
        with (root / 'lock').open('a') as handle:
            try:
                fcntl.flock(handle, fcntl.LOCK_EX | fcntl.LOCK_NB)
            except BlockingIOError:
                return True
        return False
    except FileNotFoundError:
        return False


def process_identity(pid):
    process = Path('/proc') / str(pid)
    command = process.joinpath('cmdline').read_bytes().split(b'\0')
    stat = process.joinpath('stat').read_text()
    # comm may itself contain spaces or parentheses; fields after the final ')'
    # start with field 3. Linux starttime is field 22 and is stable for this PID.
    started = stat[stat.rfind(')') + 2:].split()[19]
    return [os.fsdecode(value) for value in command if value], started


def owns_supervisor(root, metadata):
    try:
        command, started = process_identity(metadata['pid'])
        marker = command.index('--state-dir')
        return (str(Path(__file__).resolve()) in command and '_serve' in command
                and command[marker + 1] == str(root)
                and metadata.get('processStartTime') == started)
    except (OSError, ValueError, KeyError, IndexError):
        return False


def launch(command, root, name, env=None):
    with (root / (name + '.log')).open('ab') as output:
        process = subprocess.Popen([str(x) for x in command], env=env, stdout=output, stderr=output)
    CHILDREN.append(process)
    return process


def stop_children(mysql=None, client=None):
    # Only children created by this supervisor are eligible for termination.
    # In particular, provisioning must not outlive a failed or cancelled start.
    children = list(CHILDREN)
    for child in reversed(children):
        if child is mysql or child.poll() is not None:
            continue
        child.terminate()
        try:
            child.wait(timeout=15)
        except subprocess.TimeoutExpired:
            child.kill()
            child.wait(timeout=5)
    if mysql and mysql.poll() is None:
        try:
            subprocess.run(client + ['-e', 'SHUTDOWN'], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=10)
            mysql.wait(timeout=30)
        except (OSError, subprocess.SubprocessError):
            mysql.terminate()
            try:
                mysql.wait(timeout=15)
            except subprocess.TimeoutExpired:
                mysql.kill()
                mysql.wait(timeout=5)
    cleanup = {'schemaVersion': 1, 'ownedChildProcessesStopped': all(child.poll() is not None for child in children),
               'mysqlStopped': mysql is None or mysql.poll() is not None,
               'remainingProcessIds': [child.pid for child in children if child.poll() is None]}
    cleanup['cleanupCompleted'] = cleanup['ownedChildProcessesStopped'] and cleanup['mysqlStopped']
    # Never discard the handles for a process that has not been proved stopped.
    CHILDREN[:] = [child for child in children if child.poll() is None]
    return cleanup


def completed_cleanup(root):
    """A released supervisor lock alone is not proof that its DB child exited."""
    path = root / 'cleanup.json'
    if not path.is_file() or path.is_symlink():
        return False
    try:
        value = json.loads(path.read_text())
        return (value.get('schemaVersion') == 1 and value.get('cleanupCompleted') is True
                and value.get('ownedChildProcessesStopped') is True and value.get('mysqlStopped') is True
                and value.get('remainingProcessIds') == [])
    except (OSError, ValueError):
        return False


def wait_ready(check, description, timeout=60):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        for child in CHILDREN:
            if child.poll() is not None:
                raise RuntimeError(f'A demo child stopped ({child.returncode}); inspect the private runtime logs')
        try:
            if check():
                return
        except (OSError, ValueError):
            pass
        time.sleep(.25)
    raise RuntimeError(description + ' timed out')


def runtime_paths(build):
    validate_product_overrides()
    paths = {
        'simulator': build / 'tests/integration/powercommscada_auxiliary_demo_simulator',
        'server': resolve_product_executable('scada', build / 'server/app/powercommscada-server'),
        'forward': resolve_product_executable('forward', build / 'server/forward/powercomm-forwarderd'),
        'migrate': resolve_product_executable('migrate', build / 'server/tools/migrate-mysql/powercommscada-migrate-mysql'),
    }
    for name, executable in paths.items():
        if not executable.is_file():
            raise RuntimeError(f'Build the {name} executable first: {executable}')
    return paths


def serve(args):
    os.umask(0o077)
    root, build = args.state_dir, args.build_dir
    paths = runtime_paths(build)
    root.mkdir(parents=True, exist_ok=True)
    lock = (root / 'lock').open('a')
    fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
    (root / 'ready.json').unlink(missing_ok=True)
    (root / 'failure.json').unlink(missing_ok=True)
    (root / 'cleanup.json').unlink(missing_ok=True)
    write_json(root / 'supervisor.json', {'schemaVersion': 1, 'pid': os.getpid(), 'processStartTime': process_identity(os.getpid())[1]})

    for name in ('mysqld', 'mysql', 'openssl', 'node'):
        if not shutil.which(name):
            raise RuntimeError('Missing demo dependency: ' + name)
    version = subprocess.check_output(['mysqld', '--version'], text=True)
    if 'Ver 8.' not in version or 'MariaDB' in version:
        raise RuntimeError('This demo requires native MySQL 8')
    policy = PROFILES[args.scenario_profile]
    check_existing_trial(root, args.scenario_profile)
    fresh = not (root / 'secrets.json').exists()
    if fresh:
        if (root / 'mysql-data').exists():
            raise RuntimeError('Unknown existing data directory; refusing to initialize it')
        credentials = {'databasePassword': secrets.token_hex(24), 'bootstrapPassword': 'admin123', 'loginPassword': 'admin123'}
        credentials['pepper'] = secrets.token_hex(32)
        allocated = set()
        credentials['httpPort'] = allocate_port(allocated, args.http_port)
        credentials['mysqlPort'] = allocate_port(allocated)
        credentials['ingressPort'] = allocate_port(allocated)
        catalog_path = policy['catalog']
        generator = "import {catalog} from './tests/e2e/" + catalog_path + "/catalog.mjs'; process.stdout.write(JSON.stringify(catalog()));"
        manifest = json.loads(subprocess.check_output(['node', '--input-type=module', '-e', generator], cwd=REPO))
        validate_trial(manifest, args.scenario_profile)
        manifest.update(origin=f'http://127.0.0.1:{credentials["httpPort"]}', channels=[
            {'module': name, 'channelId': 'fire-104' if args.scenario_profile == 'fire-monitoring' else policy['prefix'] + name, 'port': allocate_port(allocated)} for name in manifest['modules']])
        validate_trial(manifest, args.scenario_profile, credentials)
        write_json(root / 'secrets.json', credentials)
        write_json(root / 'manifest.json', manifest)
        write_json(root / 'scenario.json', {'mode': 'normal', 'overrides': {}})
    credentials = json.loads((root / 'secrets.json').read_text())
    if 'rootPassword' not in credentials:
        credentials['rootPassword'] = secrets.token_hex(24)
        write_json(root / 'secrets.json', credentials)
    manifest = json.loads((root / 'manifest.json').read_text())
    validate_trial(manifest, args.scenario_profile, credentials)
    # Ubuntu's packaged mysqld is confined by AppArmor. Keep its private files
    # in the permitted /tmp tree, while engineering inputs/secrets stay in root.
    mysql_root = Path('/tmp') / ('powercommscada-aux-mysql-' + str(os.getuid()) + '-' + hashlib.sha256(str(root).encode()).hexdigest()[:12])
    if mysql_root.exists() and (mysql_root / 'owner.json').is_file():
        if json.loads((mysql_root / 'owner.json').read_text()).get('stateDir') != str(root):
            raise RuntimeError('Private MySQL ownership marker mismatch')
    elif mysql_root.exists():
        raise RuntimeError('Unknown MySQL runtime directory; refusing to reuse it')
    else:
        mysql_root.mkdir(mode=0o700)
        write_json(mysql_root / 'owner.json', {'stateDir': str(root)})
    write_json(root / 'mysql-location.json', {'directory': str(mysql_root)})
    bootstrap_client = ['mysql', '--no-defaults', f'--socket={mysql_root}/mysql.sock', '-uroot']
    root_options = root / 'mysql-admin.cnf'
    root_options.write_text('[client]\nuser=root\npassword=' + credentials['rootPassword'] + '\nsocket=' + str(mysql_root / 'mysql.sock') + '\n')
    root_options.chmod(0o600)
    secured_client = ['mysql', '--defaults-file=' + str(root_options)]
    client = secured_client if (root / 'root-secured').exists() else bootstrap_client
    mysql = None
    try:
        if not (mysql_root / 'data').exists():
            (mysql_root / 'data').mkdir()
            with (root / 'initialize.log').open('w') as output:
                subprocess.run(['mysqld', '--no-defaults', '--initialize-insecure', f'--datadir={mysql_root}/data'], check=True, stdout=output, stderr=subprocess.STDOUT, timeout=60)
        mysql = launch(['mysqld', '--no-defaults', f'--datadir={mysql_root}/data', '--bind-address=127.0.0.1', f'--port={credentials["mysqlPort"]}', '--mysqlx=0', f'--socket={mysql_root}/mysql.sock', f'--pid-file={mysql_root}/mysql.pid', f'--log-error={mysql_root}/mysql-error.log'], root, 'mysql')
        def database_ready():
            nonlocal client
            for candidate in [secured_client] + ([] if (root / 'root-secured').exists() else [bootstrap_client]):
                if subprocess.run(candidate + ['-e', 'SELECT 1'], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL).returncode == 0:
                    client = candidate
                    return True
            return False
        wait_ready(database_ready, 'Private MySQL')
        if client is bootstrap_client:
            subprocess.run(client, input="ALTER USER 'root'@'localhost' IDENTIFIED BY '" + credentials['rootPassword'] + "';\n", text=True, check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=10)
            client = secured_client
        (root / 'root-secured').touch()
        if not (root / 'database-created').exists():
            # Generated hex password is not interpolated into argv or printed.
            sql = "CREATE DATABASE powercommscada CHARACTER SET utf8mb4 COLLATE utf8mb4_0900_as_cs;\nCREATE USER 'powercommscada_app'@'127.0.0.1' IDENTIFIED BY '" + credentials['databasePassword'] + "';\nGRANT ALL ON powercommscada.* TO 'powercommscada_app'@'127.0.0.1';\n"
            subprocess.run(client, input=sql, text=True, check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=10)
            (root / 'database-created').touch()
        env = os.environ.copy()
        env.update(POWERCOMMSCADA_MYSQL_PASSWORD=credentials['databasePassword'], POWERCOMMSCADA_BOOTSTRAP_PASSWORD=credentials['bootstrapPassword'], POWERCOMMSCADA_IDENTITY_PEPPER_V1=credentials['pepper'])
        # Confirmed empty for first migration. Subsequent starts verify the same
        # known schema without opting an existing demo into unreviewed upgrades.
        migration = [str(paths['migrate']), '--port', str(credentials['mysqlPort'])]
        if not (root / 'migrated').exists():
            migration.append('--backup-confirmed')
        with (root / 'migration.log').open('a') as log:
            subprocess.run(migration, env=product_environment('migrate', paths['migrate'], env),
                           stdout=log, stderr=log, check=True, timeout=60)
        (root / 'migrated').touch()
        certs = root / 'certificates'
        certs.mkdir(exist_ok=True)
        for name in ('localhost', 'client'):
            if not (certs / (name + '.crt')).exists():
                subprocess.run(['openssl', 'req', '-x509', '-newkey', 'rsa:2048', '-sha256', '-nodes', '-days', '365', '-keyout', str(certs / (name + '.key')), '-out', str(certs / (name + '.crt')), '-subj', '/CN=' + name, '-addext', 'subjectAltName=DNS:localhost,IP:127.0.0.1'], check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=20)
        fingerprint = hashlib.sha256(subprocess.check_output(['openssl', 'x509', '-in', str(certs / 'client.crt'), '-outform', 'DER'])).hexdigest()
        config = {'schemaVersion': 1, 'http': {'listenAddress': '127.0.0.1', 'port': credentials['httpPort']},
            'identity': {'enabled': True, 'bootstrapDefaultAdministrator': True, 'bootstrapInitialPasswordSecretRef': '' if credentials['bootstrapPassword'] == 'admin123' else 'env:POWERCOMMSCADA_BOOTSTRAP_PASSWORD', 'allowedOrigins': [manifest['origin']], 'mysql': {'host': '127.0.0.1', 'port': credentials['mysqlPort'], 'databaseName': 'powercommscada', 'username': 'powercommscada_app', 'passwordSecretRef': 'env:POWERCOMMSCADA_MYSQL_PASSWORD'}, 'passwordPepperSecretRefs': {'identity.password.pepper.v1': 'env:POWERCOMMSCADA_IDENTITY_PEPPER_V1'}},
            'control': {**dict.fromkeys(CONTROL_FLAGS, False), 'enabled': not policy['readOnly']}, 'forwardIngress': {'enabled': True, 'listenAddress': '127.0.0.1', 'port': credentials['ingressPort'], 'serverCertificatePath': str(certs / 'localhost.crt'), 'serverPrivateKeyPath': str(certs / 'localhost.key'), 'caCertificatePath': str(certs / 'client.crt'), 'registrations': [{'nodeId': manifest['nodeId'], 'machineIdentityId': 'aux-machine', 'certificateSha256': fingerprint, 'projectIds': [manifest['projectId']]}]}}
        write_json(root / 'server.json', config)
        simulator = ['node', REPO / 'tests/e2e/counter-input/simulator.mjs'] if policy.get('nodeSimulator') else [paths['simulator']]
        launch(simulator + [root / 'manifest.json', root / 'scenario.json'], root, 'simulator', env)
        launch([paths['server'], '-c', root / 'server.json'], root, 'scada', env)
        def healthy():
            with urllib.request.urlopen(manifest['origin'] + '/api/v1/health', timeout=2) as response:
                return response.status == 200
        wait_ready(healthy, 'SCADA HTTP startup')
        forward = root / 'forward'
        forward.mkdir(exist_ok=True)
        forward_args = [paths['forward'], '--data-dir', forward, '--managed-snapshot', forward / 'applied.json', '--managed-node-id', manifest['nodeId'], '--managed-authority-id', 'scada-aux-demo', '--managed-machine-id', 'aux-machine', '--scada-host', '127.0.0.1', '--scada-port', str(credentials['ingressPort']), '--scada-peer-name', 'localhost', '--scada-client-cert', certs / 'client.crt', '--scada-client-key', certs / 'client.key', '--scada-ca', certs / 'localhost.crt', '--allow-first-activation']
        if not policy['readOnly']:
            forward_args += ['--control-simulation-journal', forward / 'simulation.sqlite']
        launch(forward_args, root, 'forward', env)
        wait_ready(lambda: 'READY' in (root / 'simulator.log').read_text(), 'IEC104 simulator listeners')
        time.sleep(2)
        provision = launch(['node', str(REPO / ('tests/e2e/' + policy['catalog'] + '/provision.mjs')), str(root)], root, 'provision', env)
        result = provision.wait(timeout=240)
        if result:
            raise RuntimeError('Private engineering provisioning failed; retain its operation evidence before retrying')
        CHILDREN.remove(provision)
        write_json(root / 'access.json', {'url': manifest['origin'] + '/ops', 'username': 'admin', 'password': credentials['loginPassword']})
        verified = json.loads((root / 'verified.json').read_text())
        write_json(root / 'ready.json', {'url': manifest['origin'] + '/ops', 'pid': os.getpid(), **verified})
        while True:
            for child in CHILDREN:
                if child.poll() is not None:
                    raise RuntimeError('A demo process exited; all remaining processes are being stopped')
            time.sleep(1)
    except BaseException as error:
        if not isinstance(error, KeyboardInterrupt):
            write_json(root / 'failure.json', {'error': str(error)})
        raise
    finally:
        (root / 'ready.json').unlink(missing_ok=True)
        cleanup = {'schemaVersion': 1, 'cleanupCompleted': False, 'ownedChildProcessesStopped': False,
                   'mysqlStopped': mysql is None or mysql.poll() is not None,
                   'remainingProcessIds': [child.pid for child in CHILDREN if child.poll() is None]}
        try:
            cleanup = stop_children(mysql, client)
        finally:
            # A failed SHUTDOWN/signal must never be mistaken for safe deletion
            # by an external package acceptance runner.
            write_json(root / 'cleanup.json', cleanup)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action', choices=['start', 'stop', 'status', 'scenario', '_serve'])
    parser.add_argument('scenario', nargs='?', choices=['normal', 'alarm'])
    parser.add_argument('--state-dir', type=Path, default=REPO / 'runtime/auxiliary-six-module')
    parser.add_argument('--build-dir', type=Path, default=REPO / '.build/linux')
    parser.add_argument('--http-port', type=int, default=18080)
    parser.add_argument('--scenario-profile', choices=list(PROFILES), default='six-module')
    args = parser.parse_args()
    args.state_dir, args.build_dir = args.state_dir.resolve(), args.build_dir.resolve()
    root = args.state_dir
    if not 0 <= args.http_port <= 65535:
        parser.error('--http-port must be 0 (allocate loopback port) or a valid port')
    if args.action in ('start', '_serve'):
        validate_product_overrides()
        check_existing_trial(root, args.scenario_profile)
    elif (root / 'manifest.json').exists():
        validate_trial(json.loads((root / 'manifest.json').read_text()), args.scenario_profile)
    if args.action == '_serve':
        signal.signal(signal.SIGTERM, lambda *_: (_ for _ in ()).throw(KeyboardInterrupt()))
        try:
            serve(args)
        except KeyboardInterrupt:
            pass
    elif args.action == 'start':
        if live(root):
            print(json.dumps(json.loads((root / 'ready.json').read_text()) if (root / 'ready.json').exists() else {'status': 'starting'}, ensure_ascii=False))
            return
        root.mkdir(parents=True, exist_ok=True, mode=0o700)
        with (root / 'supervisor.log').open('ab') as log:
            process = subprocess.Popen([sys.executable, str(Path(__file__).resolve()), '_serve', '--state-dir', str(root), '--build-dir', str(args.build_dir), '--http-port', str(args.http_port), '--scenario-profile', args.scenario_profile], cwd=REPO, env=os.environ.copy(), stdout=log, stderr=log, start_new_session=True)
        deadline = time.monotonic() + 300
        while time.monotonic() < deadline:
            if (root / 'ready.json').exists() and live(root):
                print((root / 'ready.json').read_text())
                return
            if process.poll() is not None:
                raise RuntimeError('Demo startup failed; inspect ' + str(root / 'supervisor.log'))
            time.sleep(.5)
        process.terminate()
        try:
            process.wait(timeout=45)
        except subprocess.TimeoutExpired:
            os.killpg(process.pid, signal.SIGKILL)
            process.wait(timeout=5)
        raise RuntimeError('Startup timed out and its private processes were stopped; inspect provision.log')
    elif args.action == 'status':
        print((root / 'ready.json').read_text() if live(root) and (root / 'ready.json').exists() else json.dumps({'status': 'starting' if live(root) else 'stopped'}))
    elif args.action == 'stop':
        if live(root):
            metadata = json.loads((root / 'supervisor.json').read_text())
            if not owns_supervisor(root, metadata):
                raise RuntimeError('Supervisor identity mismatch; refusing to signal')
            os.kill(metadata['pid'], signal.SIGTERM)
            wait_ready(lambda: not live(root), 'Graceful demo stop')
        if (root / 'mysql-location.json').exists() and not completed_cleanup(root):
            raise RuntimeError('Private child cleanup is not proven; preserve the MySQL directory and inspect cleanup.json')
        print('Stopped. Engineering database and Forward state retained.')
    else:
        if not args.scenario or not live(root):
            parser.error('scenario requires a running demo and normal|alarm')
        write_json(root / 'scenario.json', {'mode': args.scenario, 'overrides': {}})
        print('Simulator input scenario: ' + args.scenario)


if __name__ == '__main__':
    try:
        main()
    except (OSError, ValueError, RuntimeError, subprocess.SubprocessError) as error:
        sys.exit(str(error))
