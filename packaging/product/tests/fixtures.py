"""Small package fixtures; no host database, system accounts or services."""
import hashlib
import json
from pathlib import Path
import sys

PRODUCT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(PRODUCT))
import package
import deploy


DAEMON = r'''#!/usr/bin/python3
import argparse, json, os, signal, socket, sys, sqlite3
from http.server import BaseHTTPRequestHandler, HTTPServer
if '--version' in sys.argv:
    print('powercommscada-server 0.1.0')
    sys.exit(0)
if '--instance' in sys.argv and '--initialize-only' in sys.argv:
    def option(name): return sys.argv[sys.argv.index(name)+1]
    settings = {'listen':'127.0.0.1','port':int(option('--port')),'origin':option('--origin'),
                'scadaConfig':option('--scada-config'),'scadaSecrets':option('--scada-secrets'),
                'managedForwardConfig':option('--managed-forward-config')}
    file = option('--data-dir')+'/instance.sqlite'
    fd = os.open(file, os.O_CREAT|os.O_EXCL|os.O_RDWR, 0o600);os.close(fd)
    with sqlite3.connect(file) as db:
        db.execute('PRAGMA user_version=1')
        db.execute('CREATE TABLE instance(id INTEGER PRIMARY KEY, settings BLOB)')
        db.execute('INSERT INTO instance VALUES(1,?)',(json.dumps(settings).encode(),))
    sys.exit(0)
if '--managed-snapshot' in sys.argv:
    notification = socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM)
    notification.sendto(b'READY=1', os.environ['NOTIFY_SOCKET'])
    signal.signal(signal.SIGTERM, lambda *_: sys.exit(0))
    while True: signal.pause()
if '--instance' in sys.argv:
    port = int(sys.argv[sys.argv.index('--port')+1]);component = 'Instance'
elif '-c' in sys.argv:
    config = json.load(open(sys.argv[sys.argv.index('-c')+1]))
    port = config['http']['port']
    component = 'Scada'
else:
    port = int(sys.argv[sys.argv.index('--management-port')+1])
    component = 'Forward'
class Handler(BaseHTTPRequestHandler):
    def do_GET(self):
        if component == 'Scada':
            report = {'service':'powercommscada-server','version':'0.1.0','status':'ok',
                      'checks':[{'name':n,'status':'ok'} for n in ('module-lifecycle','transport','forward-ingress')]}
        elif component == 'Instance': report = {'schemaVersion':'1','phase':'unconfigured','business':None}
        else: report = {'data':{'status':'ready'}}
        body = json.dumps(report).encode()
        self.send_response(200); self.send_header('Content-Length', str(len(body)))
        self.end_headers(); self.wfile.write(body)
    def log_message(self, *_): pass
HTTPServer(('127.0.0.1',port),Handler).serve_forever()
'''


def update_manifest(root):
    manifest = json.loads((root / 'manifest.json').read_text())
    for name, metadata in manifest['files'].items():
        path = root / name
        metadata.update(sha256=hashlib.sha256(path.read_bytes()).hexdigest(), size=path.stat().st_size,
                        executable=bool(path.stat().st_mode & 0o111))
    (root / 'manifest.json').write_text(json.dumps(manifest))
    (root / 'manifest.json').chmod(0o644)
    return manifest


def make_package(root: Path):
    root.mkdir(mode=0o755)
    manifest = {'schemaVersion':2,'product':'PowerCommSCADA','productVersion':'0.1.0','packageId':'fixture-1',
                'build':{'layoutVersion':2,'configuration':'Debug'},'components':['Forward','Scada'],
                'requiredFiles':{name:sorted(files) for name,files in package.MINIMUM_FILES.items()},
                'sources':{name:{'revision':'1'*40,'dirty':True,'workingDiffSha256':'2'*64}
                           for name in ('product','framework')},
                'compatibility':{'status':'development-evidence','releaseCompatibilityVerified':False},
                'releaseEligible':False,'files':{}}
    names = set.union(*package.MINIMUM_FILES.values())
    names.update({'lib/libforward.so','lib/libscada.so','lib/libshared.so',
                  'share/powercomm/product/templates/powercomm-scada.service.in',
                  'share/powercomm/product/templates/powercomm-forwarder.service.in'})
    for name in sorted(names):
        owners = [component for component in ('Forward','Scada') if name in package.MINIMUM_FILES[component]]
        if name.startswith('lib/'):
            owners = ['Forward'] if 'forward' in name else ['Scada'] if 'scada' in name else ['Forward','Scada']
        if '/templates/' in name:
            owners = ['Scada'] if 'scada' in name else ['Forward']
        path = root / name
        path.parent.mkdir(parents=True,exist_ok=True)
        path.write_text('fixture\n')
        if name.startswith('share/powercomm/product/'):
            relative = name.removeprefix('share/powercomm/product/')
            path.write_bytes((PRODUCT / relative).read_bytes())
        if name in {'bin/powercomm-forwarderd','bin/powercommscada-server'}:
            path.write_text(DAEMON)
        if name == 'bin/powercomm-launch':
            path.write_text('#!/bin/sh\nroot=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)\nexec "$root/bin/powercomm-forwarderd" "$@"\n')
        if name == 'bin/powercomm-scada-launch':
            path.write_bytes((PRODUCT / 'powercomm-scada-launch').read_bytes())
        path.chmod(0o755 if name.startswith('bin/') else 0o644)
        manifest['files'][name] = {'components':owners}
    (root / 'manifest.json').write_text(json.dumps(manifest))
    for directory in root.rglob('*'):
        if directory.is_dir(): directory.chmod(0o755)
    return update_manifest(root)


def install_fixture(directory: Path, scenario='central', role='center'):
    source = directory / 'source'
    make_package(source)
    plan = deploy.scenario_plan(scenario,role,prefix=directory/'prefix',config_dir=directory/'config',data_dir=directory/'data')
    record = deploy._stage_installation(source,plan,check_runtime=False,allow_unconfigured=scenario=='unconfigured')
    return record, (Path(record['prefix'])/'current').resolve()
