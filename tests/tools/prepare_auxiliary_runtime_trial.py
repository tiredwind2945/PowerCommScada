"""Wire only the retained private trial to an authenticated local Forward."""
import hashlib
import json
import os
from pathlib import Path
import socket
import subprocess

repo = Path(__file__).resolve().parents[2]
root = repo / 'runtime/auxiliary-creation-20261017'
def write(name, value):
    path = root / name
    path.write_text(json.dumps(value, ensure_ascii=False, indent=2))
    path.chmod(0o600)
def port():
    with socket.socket() as listener:
        listener.bind(('127.0.0.1', 0))
        return listener.getsockname()[1]

manifest_path = root / 'runtime-trial.json'
if manifest_path.exists():
    trial = json.loads(manifest_path.read_text())
else:
    trial = {'nodeId': 'huaian-review-node', 'machineId': 'huaian-review-machine',
             'purpose': 'simulation', 'simulatorPort': port(), 'ingressPort': port()}
    write('runtime-trial.json', trial)
certs = root / 'runtime-certificates'
certs.mkdir(mode=0o700, exist_ok=True)
for name in ('localhost', 'client'):
    if not (certs / (name + '.crt')).exists():
        subprocess.run(['openssl', 'req', '-x509', '-newkey', 'rsa:2048', '-sha256', '-nodes',
                        '-days', '365', '-keyout', str(certs / (name + '.key')),
                        '-out', str(certs / (name + '.crt')), '-subj', '/CN=' + name,
                        '-addext', 'subjectAltName=DNS:localhost,IP:127.0.0.1'],
                       check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=30)
        (certs / (name + '.key')).chmod(0o600)
fingerprint = hashlib.sha256(subprocess.check_output(['openssl', 'x509', '-in', str(certs / 'client.crt'), '-outform', 'DER'])).hexdigest()
config = json.loads((root / 'server.json').read_text())
assert config['http']['listenAddress'] == '127.0.0.1'
assert not config.get('control', {}).get('enabled', False)
config['forwardIngress'] = {'enabled': True, 'listenAddress': '127.0.0.1', 'port': trial['ingressPort'],
    'serverCertificatePath': str(certs / 'localhost.crt'), 'serverPrivateKeyPath': str(certs / 'localhost.key'),
    'caCertificatePath': str(certs / 'client.crt'), 'registrations': [{'nodeId': trial['nodeId'],
    'machineIdentityId': trial['machineId'], 'certificateSha256': fingerprint, 'projectIds': ['default-project']}]}
write('server.json', config)
forward = root / 'runtime-forward'
forward.mkdir(mode=0o700, exist_ok=True)
pidfile = forward / 'pid'
if pidfile.exists() and Path('/proc/' + pidfile.read_text().strip() + '/cmdline').exists():
    raise SystemExit('Existing private Forward retained; SCADA configuration prepared.')
args = [str(repo / '.build/linux-scada/server/forward/powercomm-forwarderd'), '--data-dir', str(forward),
    '--managed-snapshot', str(forward / 'applied.json'), '--managed-node-id', trial['nodeId'],
    '--managed-authority-id', 'scada-huaian-review', '--managed-machine-id', trial['machineId'],
    '--scada-host', '127.0.0.1', '--scada-port', str(trial['ingressPort']), '--scada-peer-name', 'localhost',
    '--scada-client-cert', str(certs / 'client.crt'), '--scada-client-key', str(certs / 'client.key'),
    '--scada-ca', str(certs / 'localhost.crt'), '--allow-first-activation']
with (forward / 'forward.log').open('ab') as log:
    process = subprocess.Popen(args, stdout=log, stderr=log, start_new_session=True)
pidfile.write_text(str(process.pid))
print('Private loopback-only Forward prepared. Controls remain disabled.')
