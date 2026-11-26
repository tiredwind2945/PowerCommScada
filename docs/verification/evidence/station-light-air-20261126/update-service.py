import hashlib,json,os,shutil,sqlite3,subprocess,sys,tempfile,time,uuid
from datetime import datetime,timezone
from pathlib import Path
from urllib.request import build_opener,ProxyHandler

sys.dont_write_bytecode=True
repo=Path('/home/epacs/Code/powercommscada')
root=Path('/home/epacs/powercommscada-instance-20261125')
evidence=Path(__file__).resolve().parent/(sys.argv[2] if len(sys.argv)>2 else '')
sys.path.insert(0,str(repo/'packaging/product'))
import runtime,installer,managed_mysql
from package import extract_package,verify_package
from deploy import select_release
http=build_opener(ProxyHandler({}))
def fetch(path):
 with http.open('http://127.0.0.1:18080'+path,timeout=10) as response:return response.read()
def service():
 return dict(line.split('=',1) for line in subprocess.check_output(['systemctl','--user','show',installer.service_name(root),'--property=ActiveState,SubState,UnitFileState,NRestarts,ExecMainStatus,MainPID'],text=True).splitlines())
def snapshot():
 record,release,manifest=runtime.load_deployment(root/'install/deployment.json')
 with sqlite3.connect((root/'data/scada/instance.sqlite').as_uri()+'?mode=ro',uri=True) as db:
  identity=list(db.execute('SELECT instance_id,business,version,phase FROM instance WHERE id=1').fetchone())
 marker=json.loads((root/'data/scada/mysql-control/ready.json').read_text())
 def sql(query):return managed_mysql.mysql('/usr/bin/mysql',root/'data/scada/mysql',query,root/'data/scada/mysql-control/admin.cnf')
 counts=dict(zip(['projects','revisions','channels','points','published'],map(int,sql('SELECT (SELECT COUNT(*) FROM powercommscada.projects),(SELECT COUNT(*) FROM powercommscada.project_revisions),(SELECT COUNT(*) FROM powercommscada.project_channels),(SELECT COUNT(*) FROM powercommscada.logical_points),(SELECT COUNT(*) FROM powercommscada.projects WHERE active_revision_id IS NOT NULL);').strip().split('\t'))))
 def definition_digest(table):
  # Live engineering rows contain binary definitions; hash lossless hex cells.
  columns=sql("SELECT COLUMN_NAME FROM information_schema.COLUMNS WHERE TABLE_SCHEMA='powercommscada' AND TABLE_NAME='"+table+"' ORDER BY ORDINAL_POSITION;").strip().splitlines()
  cells=["IFNULL(HEX(`"+column.replace('`','``')+"`),'NULL')" for column in columns]
  rows=sql("SELECT CONCAT_WS('|',"+','.join(cells)+") FROM powercommscada."+table+';').splitlines()
  return hashlib.sha256('\n'.join(sorted(rows)).encode()).hexdigest()
 definitions={table:definition_digest(table) for table in ['projects','project_revisions','project_channels','logical_points']}
 result={'timestamp':datetime.now(timezone.utc).isoformat(),'packageId':record['packageId'],'instance':identity,'mysql':{k:marker[k] for k in ['serverUuid','port','schema']},'counts':counts,'definitionSha256':definitions,'configSha256':{k:hashlib.sha256(Path(v).read_bytes()).hexdigest() for k,v in record['configRefs'].items()},'adminSha256':hashlib.sha256((root/'data/scada/mysql-control/admin.cnf').read_bytes()).hexdigest(),'health':json.loads(fetch('/api/v1/health')),'service':service(),'sharedMysql':{'pid':236639,'startTicks':Path('/proc/236639/stat').read_text().rsplit(')',1)[1].split()[19]},'preview':subprocess.check_output(['systemctl','--user','show','powercommscada-aux-v2-preview.service','--property=MainPID,ActiveState,SubState'],text=True)}
 assert result['health']['status']=='ok' and all(c['status']=='ok' for c in result['health']['checks'])
 assert all(result['service'][k]==v for k,v in {'ActiveState':'active','SubState':'running','UnitFileState':'enabled','NRestarts':'0','ExecMainStatus':'0'}.items())
 return result
def save(name,value):
 (evidence/name).write_text(json.dumps(value,ensure_ascii=False,indent=2)+'\n')

if sys.argv[1]=='before':
 result=snapshot();save('before.json',result);print(json.dumps({'phase':'before','instance':result['instance'],'counts':result['counts']}));sys.exit(0)
before=json.loads((evidence/'before.json').read_text())
if sys.argv[1]=='update':
 package=json.loads((evidence/'build-package.log').read_text().splitlines()[-1]);save('package.json',package)
 assert hashlib.sha256(Path(package['package']).read_bytes()).hexdigest()==package['sha256']
 old,_,_=runtime.load_deployment(root/'install/deployment.json');old_target=os.readlink(root/'install/current')
 old_install=json.loads((root/'installation.json').read_text())
 assert old['packageId']==before['packageId'] and old_install['instanceId']==before['instance'][0]
 with tempfile.TemporaryDirectory(prefix='pc-station-controls-stage-') as temp:
  source=Path(temp);extract_package(Path(package['package']),source);manifest=verify_package(source,check_runtime=True)
  release=root/'install/releases'/manifest['packageId']
  installed=select_release(source,release,manifest,['Forward','Scada']);verify_package(release)
 new=dict(old,packageId=installed['packageId'],productVersion=installed['productVersion'],sourceManifestSha256=installed['sourceManifestSha256'])
 def switch(record,target,installation):
  runtime.atomic_json(root/'install/deployment.json',record)
  temporary=root/'install'/('.current-'+uuid.uuid4().hex);temporary.symlink_to(target);os.replace(temporary,root/'install/current')
  runtime.atomic_json(root/'installation.json',installation)
  runtime.load_deployment(root/'install/deployment.json')
 def command(action):subprocess.run(['systemctl','--user',action,installer.service_name(root)],check=True,timeout=180)
 def ready():
  end=time.monotonic()+60
  while time.monotonic()<end:
   try:
    health=json.loads(fetch('/api/v1/health'))
    with sqlite3.connect((root/'data/scada/instance.sqlite').as_uri()+'?mode=ro',uri=True) as db:
     phase=db.execute('SELECT phase FROM instance WHERE id=1').fetchone()[0]
    if phase=='running' and health['status']=='ok' and all(c['status']=='ok' for c in health['checks']):return
   except Exception:pass
   time.sleep(1)
  raise RuntimeError('Updated service did not become healthy')
 start=time.monotonic();command('stop')
 try:
  switch(new,'releases/'+new['packageId'],dict(old_install,packageId=new['packageId']))
  command('start');ready()
 except BaseException:
  command('stop');switch(old,old_target,old_install);command('start');ready();raise
 assert hashlib.sha256(Path(package['installer']).read_bytes()).hexdigest()==package['installerSha256']
 shutil.copy2(package['installer'],repo/'install/bin/powercommscada-installer.pyz')
 (repo/'install/bin/powercommscada-installer.pyz.sha256').write_text(package['installerSha256']+'  powercommscada-installer.pyz\n')
 save('program-switch.json',{'packageId':new['packageId'],'elapsedSeconds':round(time.monotonic()-start,3),'rollback':False})
result=snapshot()
for key in ['instance','mysql','counts','definitionSha256','configSha256','adminSha256','sharedMysql','preview']:assert result[key]==before[key],key
web=json.loads((repo/'.build/blank-review-20261124/web/scada/web-build.json').read_text())
assets=[]
for asset in web['assets']:
 digest=hashlib.sha256(fetch(asset['url'])).hexdigest();assert digest==asset['sha256'],asset['url'];assets.append({'url':asset['url'],'sha256':digest,'matched':True})
assert hashlib.sha256(fetch('/ops')).hexdigest()==next(a['sha256'] for a in web['assets'] if a['url']=='/index.html')
save('served-assets.json',assets);result['servedResources']=len(assets);save(sys.argv[1]+'.json',result)
print(json.dumps({'passed':True,'packageId':result['packageId'],'counts':result['counts'],'resources':len(assets),'healthChecks':len(result['health']['checks']),'dataPreserved':True},ensure_ascii=False))
