"""Restart only this task's private SCADA, retaining its MySQL and draft data."""
import argparse
import json
import os
from pathlib import Path
import signal
import subprocess
import time
import urllib.request

parser=argparse.ArgumentParser();parser.add_argument('--migrate',action='store_true');args=parser.parse_args()
repo = Path(__file__).resolve().parents[2]
root = repo / 'runtime/auxiliary-creation-20261017'
ready = json.loads((root / 'ready.json').read_text())
credentials = json.loads((root / 'secrets.json').read_text())
pid = ready['serverPid']
command = Path(f'/proc/{pid}/cmdline')
if command.exists() and command.read_bytes():
    if str(root / 'server.json').encode() not in command.read_bytes().split(b'\0'):
        raise RuntimeError('Private server process identity changed')
    os.kill(pid, signal.SIGTERM)
    for _ in range(100):
        if not command.exists() or not command.read_bytes():
            break
        time.sleep(.1)
    else:
        raise RuntimeError('Private server is still stopping')
environment = os.environ.copy()
environment['QT_LOGGING_RULES']='scada.engineering.debug=true'
environment.update(POWERCOMMSCADA_MYSQL_PASSWORD=credentials['databasePassword'],
                   POWERCOMMSCADA_BOOTSTRAP_PASSWORD=credentials['bootstrapPassword'],
                   POWERCOMMSCADA_IDENTITY_PEPPER_V1=credentials['pepper'])
if args.migrate:
    backup=root/'before-schema34.sql'
    if not backup.exists():
        descriptor=os.open(backup,os.O_WRONLY|os.O_CREAT|os.O_EXCL,0o600)
        db_environment=environment.copy();db_environment['MYSQL_PWD']=credentials['databasePassword']
        with os.fdopen(descriptor,'wb') as output:
            subprocess.run(['mysqldump','--no-defaults','--protocol=TCP','-h127.0.0.1','-P'+str(credentials['mysqlPort']),'-upowercommscada_app','--no-tablespaces','--single-transaction','--set-gtid-purged=OFF','powercommscada'],env=db_environment,stdout=output,stderr=subprocess.DEVNULL,check=True,timeout=60)
    with (root/'migration34.log').open('ab') as log:
        subprocess.run([str(repo/'.build/linux-scada/server/persistence/adapters/mysql/powercommscada-migrate-mysql'),'--port',str(credentials['mysqlPort']),'--backup-confirmed'],env=environment,stdout=log,stderr=log,check=True,timeout=60)
with (root / 'scada.log').open('ab') as log:
    server = subprocess.Popen([str(repo / '.build/linux-scada/server/app/powercommscada-server'), '-c', str(root / 'server.json')], env=environment, stdout=log, stderr=log, start_new_session=True)
for _ in range(100):
    if server.poll() is not None:
        raise RuntimeError('Private SCADA startup failed')
    try:
        with urllib.request.urlopen(ready['origin'] + '/api/v1/health', timeout=1) as response:
            if response.status == 200:
                break
    except OSError:
        pass
    time.sleep(.1)
else:
    raise RuntimeError('Private SCADA startup timeout')
ready['serverPid'] = server.pid
(root / 'ready.json').write_text(json.dumps(ready, indent=2))
(root / 'ready.json').chmod(0o600)
print('Private SCADA restarted; existing drafts retained.')
