import hashlib,json,sqlite3,subprocess,sys
from datetime import datetime,timezone
from pathlib import Path
from urllib.request import build_opener,ProxyHandler
sys.dont_write_bytecode=True
repo=Path('/home/epacs/Code/powercommscada');root=Path('/home/epacs/powercommscada-instance-20261125')
evidence=repo/'docs/verification/evidence/auxiliary-graphics-blank-deploy-20261126'
sys.path.insert(0,str(repo/'packaging/product'))
import runtime,installer,managed_mysql
phase=sys.argv[1]
record,release,manifest=runtime.load_deployment(root/'install/deployment.json')
with sqlite3.connect((root/'data/scada/instance.sqlite').as_uri()+'?mode=ro',uri=True) as db:
 identity=list(db.execute('SELECT instance_id,business,version,phase FROM instance WHERE id=1').fetchone())
 quick=db.execute('PRAGMA quick_check').fetchone()[0]
 sqlite_counts={t:db.execute('SELECT COUNT(*) FROM '+t).fetchone()[0] for t in ['instance','operations','audit']}
marker=json.loads((root/'data/scada/mysql-control/ready.json').read_text())
sql="SELECT @@server_uuid,@@datadir; SELECT (SELECT COUNT(*) FROM powercommscada.logical_points),(SELECT COUNT(*) FROM powercommscada.project_channels),(SELECT COUNT(*) FROM powercommscada.projects),(SELECT COUNT(*) FROM powercommscada.projects WHERE active_revision_id IS NOT NULL),(SELECT COUNT(*) FROM powercommscada.project_revisions),(SELECT MAX(logical_version) FROM powercommscada.powercommscada_schema_migrations); SELECT COUNT(*),COALESCE(SUM(revoked_at IS NULL),0) FROM powercommscada.iam_sessions;"
lines=managed_mysql.mysql('/usr/bin/mysql',root/'data/scada/mysql',sql,root/'data/scada/mysql-control/admin.cnf').splitlines()
uuid,datadir=lines[0].split('\t')
assert uuid==marker['serverUuid'] and Path(datadir)==root/'data/scada/mysql'
counts=dict(zip(['points','channels','projects','published','revisions','migration'],map(int,lines[1].split('\t'))))
sessions=dict(zip(['total','unrevoked'],map(int,lines[2].split('\t'))))
http=build_opener(ProxyHandler({}))
def fetch(path):
 with http.open('http://127.0.0.1:18080'+path,timeout=15) as response:return response.read()
health=json.loads(fetch('/api/v1/health'));business=json.loads(fetch('/api/v1/web/business'))
service=dict(line.split('=',1) for line in subprocess.check_output(['systemctl','--user','show',installer.service_name(root),'--property=ActiveState,SubState,UnitFileState,NRestarts,ExecMainStatus,MainPID,KillMode,TimeoutStopUSec'],text=True).splitlines())
shared={'pid':236639,'startTicks':Path('/proc/236639/stat').read_text().rsplit(')',1)[1].split()[19]}
preview=dict(line.split('=',1) for line in subprocess.check_output(['systemctl','--user','show','powercommscada-aux-v2-preview.service','--property=MainPID,ActiveState,SubState'],text=True).splitlines())
result={'timestamp':datetime.now(timezone.utc).isoformat(),'packageId':record['packageId'],'instance':identity,'sqliteQuickCheck':quick,'sqliteCounts':sqlite_counts,'mysql':{k:marker[k] for k in ['serverUuid','port','schema']},'counts':counts,'sessions':sessions,'configRefSha256':{k:hashlib.sha256(Path(p).read_bytes()).hexdigest() for k,p in record['configRefs'].items()},'privateAdminSha256':hashlib.sha256((root/'data/scada/mysql-control/admin.cnf').read_bytes()).hexdigest(),'business':business,'health':health,'service':service,'sharedMysql':shared,'preview':preview,'releaseDirectories':len(list((root/'install/releases').iterdir()))}
assert quick=='ok' and identity[1:]==['auxiliary',1,'running']
assert all(service[k]==v for k,v in {'ActiveState':'active','SubState':'running','UnitFileState':'enabled','NRestarts':'0','ExecMainStatus':'0'}.items())
assert health['status']=='ok' and all(c['status']=='ok' for c in health['checks'])
assert business['state']=='fixed' and business['business']=='auxiliary' and business['runtimeReady'] and business['writable'] is False
if phase!='before':
 before=json.loads((evidence/'before.json').read_text())
 assert identity[0]!=before['instance'][0] and uuid!=before['mysql']['serverUuid']
 assert result['privateAdminSha256']!=before['privateAdminSha256']
 assert result['configRefSha256']['scadaSecrets']!=before['configRefSha256']['scadaSecrets']
 assert counts=={'points':0,'channels':0,'projects':1,'published':0,'revisions':0,'migration':65}
 assert shared==before['sharedMysql'] and preview==before['preview']
 assert result['releaseDirectories']==1
 assert not Path('/proc/'+before['service']['MainPID']).exists()
 web=json.loads((repo/'.build/blank-review-20261124/web/scada/web-build.json').read_text())
 assets=[]
 for asset in web['assets']:
  digest=hashlib.sha256(fetch(asset['url'])).hexdigest();assert digest==asset['sha256'],asset['url']
  assets.append({'url':asset['url'],'sha256':digest,'matched':True})
 index_sha=hashlib.sha256(fetch('/engineering')).hexdigest()
 assert index_sha==manifest['webIndexSha256']==next(a['sha256'] for a in web['assets'] if a['url']=='/index.html')
 result['servedResources']=len(assets);result['indexSha256']=index_sha
 (evidence/'served-assets.json').write_text(json.dumps(assets,indent=2)+'\n')
 if phase=='final':
  previous=json.loads((evidence/'before-restart.json').read_text())
  for key in ['instance','mysql','counts','configRefSha256','privateAdminSha256']:
   assert result[key]==previous[key],key
  assert result['service']['MainPID']!=previous['service']['MainPID']
  assert sessions['unrevoked']==0
(evidence/(phase+'.json')).write_text(json.dumps(result,ensure_ascii=False,indent=2)+'\n')
print(json.dumps({k:result[k] for k in ['packageId','instance','mysql','counts','sessions','service']} | {'phase':phase,'health':health['status'],'healthChecks':len(health['checks']),'servedResources':result.get('servedResources'),'sharedMysqlUnchanged':phase!='before'},ensure_ascii=False))
