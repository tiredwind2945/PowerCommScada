from pathlib import Path
import hashlib,json,os,subprocess,sys,tempfile,time,urllib.request
sys.dont_write_bytecode=True
SOURCE=Path('/tmp/powercomm-business-reselect-source');ROOT=Path('/home/epacs/powercommscada-blank-20261119');prefix=ROOT/'install'
sys.path.insert(0,str(SOURCE/'packaging/product'))
from package import extract_package,verify_package
from deploy import select_release
import runtime
archive=next((SOURCE/'.build/delivery-artifacts').glob('*.tar.gz'))
record_path=prefix/'deployment.json';record=json.loads(record_path.read_text());old_id=record['packageId']
assert old_id=='0.1.0-1dbe160cb788-20261119T103419Z'
assert (prefix/'current').resolve()==prefix/'releases'/old_id
with tempfile.TemporaryDirectory(prefix='business-update-stage-') as temporary:
 stage=Path(temporary)/'source';stage.mkdir(mode=0o755);extract_package(archive,stage);manifest=verify_package(stage)
 assert manifest['releaseEligible'] is False
 assert manifest['sources']['framework']['revision']=='9a44409ab13d45c60aa390f683dbd8a115f5ca4d'
 new_id=manifest['packageId'];target=prefix/'releases'/new_id;assert not target.exists()
 installed=select_release(stage,target,manifest,['Forward','Scada']);verify_package(target)
secret=runtime.secrets_environment(ROOT/'config/scada/secrets.env');env=os.environ.copy();env['MYSQL_PWD']=secret['POWERCOMMSCADA_MYSQL_PASSWORD']
client=['mysql','--no-defaults','--protocol=TCP','--host=127.0.0.1','--port=13317','--user=powercommscada_app','--database=powercommscada','--batch','--skip-column-names']
def sql(q):return subprocess.check_output(client+['-e',q],env=env,text=True,timeout=30).strip()
assert sql('SELECT @@server_uuid')=='799188d4-e18c-11f1-a48e-48ea624ba0e3'
assert sql('SELECT MAX(logical_version) FROM powercommscada_schema_migrations')=='62'
opener=urllib.request.build_opener(urllib.request.ProxyHandler({}))
def api(path):
 with opener.open('http://127.0.0.1:18080'+path,timeout=10) as reply:return json.load(reply)
protected=[p for p in (ROOT/'config').rglob('*') if p.is_file()]+[ROOT/'data/scada/business-selection/state.json']
def config_hashes():return {str(p.relative_to(ROOT)):hashlib.sha256(p.read_bytes()).hexdigest() for p in protected}
tables=['projects','project_revisions','logical_points','project_channels','project_engineering_setups','project_forwarding_configs','project_publication_tasks','project_publication_batches','powercommscada_schema_migrations','iam_users','iam_roles','iam_project_users','iam_project_roles','iam_subject_role_scope_bindings','iam_role_permissions','iam_role_delegable_permissions']
def static_data():
 return {t:{'count':int(sql('SELECT COUNT(*) FROM '+t)),'sha256':hashlib.sha256('\n'.join(sorted(sql('SELECT * FROM '+t).splitlines())).encode()).hexdigest()} for t in tables}
before_business=api('/api/v1/web/business');assert before_business['business']=='forward' and before_business['version']=='1'
print('Candidate verified; stopping local service for atomic program replacement',flush=True)
subprocess.run(['systemctl','--user','stop','powercommscada-preview.service'],check=True,timeout=60)
try:
 before_hashes=config_hashes();before_data=static_data()
 Path('/tmp/business-update-cutover-before.json').write_text(json.dumps({'packageId':old_id,'business':before_business,'config':before_hashes,'tables':before_data,'activeSessionIdsSha256':hashlib.sha256(sql('SELECT session_id FROM iam_sessions WHERE revoked_at IS NULL ORDER BY session_id').encode()).hexdigest()},indent=2)+'\n')
 runtime.atomic_json(record_path,{**record,'packageId':new_id,'productVersion':manifest['productVersion'],'sourceManifestSha256':installed['sourceManifestSha256']})
 link=prefix/'current.business-update';assert not link.exists() and not link.is_symlink();link.symlink_to(Path('releases')/new_id);os.replace(link,prefix/'current');switched=True
 subprocess.run(['systemctl','--user','start','powercommscada-preview.service'],check=True,timeout=180)
 health=api('/api/v1/health');business=api('/api/v1/web/business')
 assert health['status']=='ok' and all(c['status']=='ok' for c in health['checks']),health
 assert all(business.get(k)==v for k,v in before_business.items()),business
 assert business['reselectable'] is True
 assert config_hashes()==before_hashes,'Configuration changed'
 assert static_data()==before_data,'Protected database tables changed'
 status=runtime.status(json.loads(record_path.read_text()))
 assert all(c['processRunning'] and c['processReady'] for c in status['components'].values()),status
 result={'packageId':new_id,'previousPackageId':old_id,'archive':str(archive),'sha256':hashlib.sha256(archive.read_bytes()).hexdigest(),'releaseEligible':False,'sources':manifest['sources'],'business':business,'health':health,'processes':status,'configurationUnchanged':True,'configHashes':before_hashes,'protectedTablesUnchanged':True,'tables':before_data,'migration':62,'databaseRecreated':False,'engineeringPublished':False,'rollbackReleaseRetained':True}
 Path('/tmp/business-update-deployed.json').write_text(json.dumps(result,ensure_ascii=False,indent=2)+'\n')
 print(json.dumps({'packageId':new_id,'business':business,'healthyChecks':len(health['checks']),'migration':62,'protectedTables':len(tables),'configurationUnchanged':True},ensure_ascii=False),flush=True)
except BaseException:
 subprocess.run(['systemctl','--user','stop','powercommscada-preview.service'],check=False,timeout=60)
 runtime.atomic_json(record_path,record)
 link=prefix/'current.business-rollback'
 if link.is_symlink():link.unlink()
 link.symlink_to(Path('releases')/old_id);os.replace(link,prefix/'current')
 subprocess.run(['systemctl','--user','start','powercommscada-preview.service'],check=False,timeout=180)
 raise
