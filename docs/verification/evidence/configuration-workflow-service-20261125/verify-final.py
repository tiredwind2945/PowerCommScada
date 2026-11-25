import os,sys,json,sqlite3,hashlib,subprocess,time,http.client,re
from pathlib import Path
sys.dont_write_bytecode=True
sys.path.insert(0,'/home/epacs/Code/powercommscada/packaging/product')
import deploy,runtime
from package import extract_package,verify_package
ROOT=Path('/home/epacs/powercommscada-instance-20261125');PREFIX=ROOT/'install'
TASK=Path('/tmp/powercomm-configuration-workflow-update');TASK.mkdir(exist_ok=True,mode=0o700)
ARCHIVE=Path('/tmp/powercomm-configuration-workflow-delivery/powercommscada-0.1.0-69e03e35b848-20261125T114222Z-x86_64.tar.gz')
EXPECTED='6057498af47f7a02bbcd5de9bf2f812825651fce32a90035f507cde6c6fa2abc'
OLD='0.1.0-69e03e35b848-20261125T110637Z'
def sha(value):return hashlib.sha256(value).hexdigest()
def sql(statement):
 data=ROOT/'data/scada/mysql'
 args=['mysql','--defaults-file='+str(ROOT/'data/scada/mysql-control/admin.cnf'),'--protocol=SOCKET','--socket='+str(data/'mysql.sock'),'--user=root','--batch','--raw','--skip-column-names','--skip-reconnect','-e',statement]
 env={'HOME':str(data),'PATH':'/usr/sbin:/usr/bin:/sbin:/bin','LC_ALL':'C','MYSQL_TEST_LOGIN_FILE':str(data/'no-login-file')}
 result=subprocess.run(args,capture_output=True,timeout=30,env=env)
 if result.returncode:raise RuntimeError('Private MySQL read failed')
 return result.stdout

def capture():
 configuration={str(p.relative_to(ROOT)):sha(p.read_bytes()) for p in sorted((ROOT/'config').rglob('*')) if p.is_file() and not p.is_symlink()}
 with sqlite3.connect((ROOT/'data/scada/instance.sqlite').as_uri()+'?mode=ro',uri=True) as c:
  instance=list(c.execute('SELECT instance_id,business,version FROM instance').fetchone())
  selection={t:sha(json.dumps(c.execute('SELECT * FROM '+t+' ORDER BY 1').fetchall(),default=lambda b:b.hex(),sort_keys=True).encode()) for t in ['instance','operations','audit']}
 with sqlite3.connect((ROOT/'data/scada/forward-config.sqlite').as_uri()+'?mode=ro',uri=True) as c:
  forward={t:sha(json.dumps(c.execute('SELECT * FROM '+t+' ORDER BY 1').fetchall(),default=lambda b:b.hex(),sort_keys=True).encode()) for t in ['metadata','channels','points','destinations','mappings','configuration_drafts']}
 uuid=sql('SELECT @@server_uuid').decode().strip();assert uuid=='d56643da-e8ad-11f1-98e4-48ea624ba0e3'
 tables=sql('SELECT TABLE_NAME FROM information_schema.TABLES WHERE TABLE_SCHEMA="powercommscada" ORDER BY TABLE_NAME').decode().split()
 selected=[t for t in tables if (t.startswith(('project_','iam_')) or t in ['projects','logical_points','powercommscada_schema_migrations']) and t not in ['iam_sessions','iam_administration_audit']]
 assert all(re.fullmatch('[a-z_]+',t) for t in selected)
 hashes={}
 # An aggregate only is persisted, never password hashes, rows or session tokens.
 for table in selected:
  columns=sql('SELECT COLUMN_NAME FROM information_schema.COLUMNS WHERE TABLE_SCHEMA="powercommscada" AND TABLE_NAME="'+table+'" ORDER BY ORDINAL_POSITION').decode().split()
  assert all(re.fullmatch('[a-z_0-9]+',column) for column in columns)
  cells=','.join('IF(`'+column+'` IS NULL,"~",HEX(CAST(`'+column+'` AS BINARY)))' for column in columns)
  ordering=','.join(str(i) for i in range(1,len(columns)+1))
  hashes[table]=sha(sql('SELECT '+cells+' FROM powercommscada.`'+table+'` ORDER BY '+ordering))
 counts={t:int(sql('SELECT COUNT(*) FROM powercommscada.`'+t+'`').decode()) for t in ['projects','project_revisions','logical_points','project_publication_tasks']}
 migration=int(sql('SELECT MAX(logical_version) FROM powercommscada.powercommscada_schema_migrations').decode());assert migration==65
 shared=Path('/proc/236639/stat');sharedStart=shared.read_text().split()[21] if shared.exists() else None
 return dict(instance=instance,configuration=configuration,selection=selection,forward=forward,databaseUuid=uuid,migration=migration,staticTables=hashes,counts=counts,sharedMysqlProcessStart=sharedStart)

def service(action):subprocess.run(['systemctl','--user',action,'powercommscada-preview.service'],check=True,timeout=90)
def get(path):
 c=http.client.HTTPConnection('127.0.0.1',18080,timeout=3);c.request('GET',path);r=c.getresponse();body=r.read();c.close();assert r.status==200;return json.loads(body)
def swap(target):
 p=PREFIX/'current.configuration-workflow-pending';assert not p.exists() and not p.is_symlink();p.symlink_to(target);os.replace(p,PREFIX/'current')

def prepare():
 assert sha(ARCHIVE.read_bytes())==EXPECTED
 stage=TASK/'payload';stage.mkdir(mode=0o700)
 extract_package(ARCHIVE,stage);manifest=verify_package(stage)
 assert manifest['build']['configuration']=='Release' and not manifest['releaseEligible']
 record=json.loads((PREFIX/'deployment.json').read_text())
 assert record['schemaVersion']==4 and record['mode']=='user' and record['prefix']==str(PREFIX) and record['packageId']==OLD
 new=PREFIX/'releases'/manifest['packageId'];assert not new.exists()
 installed=deploy.select_release(stage,new,manifest,record['components']);verify_package(new)
 before=capture();assert before['instance']==['03325fc7-9468-4700-b991-318787f7558f','auxiliary',6]
 activeBefore=sql('SELECT SHA2(session_id,256) FROM powercommscada.iam_sessions WHERE revoked_at IS NULL ORDER BY session_id').decode().split()
 (TASK/'active-sessions-before.json').write_text(json.dumps(activeBefore))
 report=dict(packageId=manifest['packageId'],sha256=EXPECTED,newRelease=str(new),installedManifest=installed,previousRecord=record,previousLink=os.readlink(PREFIX/'current'),before=before,prepared=True)
 (TASK/'prepared.json').write_text(json.dumps(report,indent=2));(TASK/'prepared.json').chmod(0o600)
 print(json.dumps({'prepared':True,'packageId':manifest['packageId'],'instance':before['instance'],'counts':before['counts'],'staticTablesVerified':len(before['staticTables'])}))

def update():
 report=json.loads((TASK/'prepared.json').read_text());recordPath=PREFIX/'deployment.json'
 assert json.loads(recordPath.read_text())==report['previousRecord'] and os.readlink(PREFIX/'current')==report['previousLink']
 before=capture();assert before==report['before'],'Current state changed since preparation'
 backup=ROOT/'control'/('pre-configuration-workflow-'+report['packageId'].rsplit('-',1)[-1]+'-ordered-'+str(time.time_ns()));backup.mkdir(mode=0o700)
 (backup/'deployment.json').write_bytes(recordPath.read_bytes());(backup/'deployment.json').chmod(0o600)
 (backup/'current-link.txt').write_text(report['previousLink']);(backup/'current-link.txt').chmod(0o600)
 with sqlite3.connect((ROOT/'data/scada/instance.sqlite').as_uri()+'?mode=ro',uri=True) as c:
  with sqlite3.connect(backup/'instance.sqlite') as out:c.backup(out)
 (backup/'instance.sqlite').chmod(0o600)
 service('stop')
 try:
  updated={**report['previousRecord'],'packageId':report['packageId'],'productVersion':report['installedManifest']['productVersion'],'sourceManifestSha256':report['installedManifest']['sourceManifestSha256']}
  runtime.atomic_json(recordPath,updated);swap(Path('releases')/report['packageId']);service('start')
  deadline=time.monotonic()+75
  while time.monotonic()<deadline:
   try:
    setting=get('/api/v1/web/business');health=get('/api/v1/health')
    with sqlite3.connect((ROOT/'data/scada/instance.sqlite').as_uri()+'?mode=ro',uri=True) as control:
     phase=control.execute('SELECT phase FROM instance WHERE id=1').fetchone()[0]
    if phase=='running' and setting.get('runtimeReady') and setting.get('business')=='auxiliary' and setting.get('version')=='6' and health.get('status')=='ok':break
   except (OSError,ValueError,AssertionError,http.client.HTTPException):pass
   time.sleep(.2)
  else:raise RuntimeError('New package readiness timed out')
  after=capture();(TASK/('comparison-'+str(time.time_ns())+'.json')).write_text(json.dumps({'before':before,'after':after},indent=2));assert after==before,'Updated state differs; inspect retained evidence'
  report.update(updated=True,after=after,businessSetting=setting,health=health,rollbackControlSnapshot=str(backup))
  (TASK/'updated.json').write_text(json.dumps(report,indent=2));(TASK/'updated.json').chmod(0o600)
  print(json.dumps({'updated':report['packageId'],'instance':after['instance'],'health':health['status'],'staticTablesPreserved':len(after['staticTables']),'configurationPreserved':True,'forwardStatePreserved':True}))
 except BaseException:
  service('stop');runtime.atomic_json(recordPath,report['previousRecord']);swap(report['previousLink']);service('start')
  (TASK/'rollback.json').write_text(json.dumps({'programRollback':True,'dataRestored':False,'previousPackage':report['previousRecord']['packageId']},indent=2))
  raise


report=json.loads((TASK/'updated.json').read_text())
state=capture()
assert state==report['before'], 'State changed after update; keep evidence for inspection'
original=json.loads((TASK/'active-sessions-before.json').read_text())
active=sql('SELECT SHA2(session_id,256) FROM powercommscada.iam_sessions WHERE revoked_at IS NULL ORDER BY session_id').decode().split()
assert all(value in active for value in original), 'An original user session disappeared'
assert len(active)==len(original), 'Verification session was not closed'
props=subprocess.check_output(['systemctl','--user','show','powercommscada-preview.service','--property=ActiveState,SubState,KillMode,NRestarts,MainPID'],text=True)
serviceState=dict(line.split('=',1) for line in props.splitlines())
assert serviceState['ActiveState']=='active' and serviceState['SubState']=='running' and serviceState['KillMode']=='mixed' and serviceState['NRestarts']=='0'
enabled=subprocess.check_output(['systemctl','--user','is-enabled','powercommscada-preview.service'],text=True).strip();assert enabled=='enabled'
health=get('/api/v1/health');assert health['status']=='ok' and all(check['status']=='ok' for check in health['checks'])
setting=get('/api/v1/web/business');assert setting['business']=='auxiliary' and setting['version']=='6' and setting['runtimeReady']
assert json.loads((PREFIX/'deployment.json').read_text())['packageId']==report['packageId']
assert (PREFIX/report['previousLink']).is_dir()
result={'passed':True,'packageId':report['packageId'],'packageSha256':EXPECTED,'instance':state['instance'],'service':serviceState,'enabled':enabled,
 'health':health,'businessSetting':setting,'staticTablesPreserved':len(state['staticTables']),'configurationAndSqlitePreserved':True,'counts':state['counts'],
 'existingSessionsPreserved':True,'activeSessions':len(active),'sharedMysqlPreserved':state['sharedMysqlProcessStart']==report['before']['sharedMysqlProcessStart'],
 'previousProgramRetained':True,'dataRestored':False,'rollbackPerformed':False}
(TASK/'final-verification.json').write_text(json.dumps(result,indent=2))
print(json.dumps({key:value for key,value in result.items() if key not in ['health','businessSetting']}|{'health':health['status'],'healthChecks':len(health['checks']),'uptimeSeconds':health['uptimeSeconds']}))
