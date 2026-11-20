from pathlib import Path
import json,hashlib,subprocess,os,sys,urllib.request
sys.dont_write_bytecode=True
root=Path('/home/epacs/powercommscada-blank-20261119');sys.path.insert(0,str(root/'install/current/share/powercomm/product'));import runtime
before=json.loads(Path('/tmp/business-update-cutover-before.json').read_text())
secret=runtime.secrets_environment(root/'config/scada/secrets.env');env=os.environ.copy();env['MYSQL_PWD']=secret['POWERCOMMSCADA_MYSQL_PASSWORD']
def sql(q):return subprocess.check_output(['mysql','--no-defaults','--protocol=TCP','--host=127.0.0.1','--port=13317','--user=powercommscada_app','--database=powercommscada','--batch','--skip-column-names','-e',q],env=env,text=True,timeout=30).strip()
assert sql('SELECT @@server_uuid')=='799188d4-e18c-11f1-a48e-48ea624ba0e3'
for name,info in before['tables'].items():
 digest=hashlib.sha256('\n'.join(sorted(sql('SELECT * FROM '+name).splitlines())).encode()).hexdigest()
 assert digest==info['sha256'],name
for name,digest in before['config'].items():assert hashlib.sha256((root/name).read_bytes()).hexdigest()==digest,name
assert hashlib.sha256(sql('SELECT session_id FROM iam_sessions WHERE revoked_at IS NULL ORDER BY session_id').encode()).hexdigest()==before['activeSessionIdsSha256']
opener=urllib.request.build_opener(urllib.request.ProxyHandler({}))
def get(path):
 with opener.open('http://127.0.0.1:18080'+path,timeout=15) as reply:return reply.read()
manifest=json.loads(Path('/tmp/powercomm-business-reselect-source/.build/linux-package/web/scada/web-build.json').read_text())
for asset in manifest['assets']:
 assert hashlib.sha256(get(asset['url'])).hexdigest()==asset['sha256'],asset['url']
health=json.loads(get('/api/v1/health'));assert health['status']=='ok' and all(c['status']=='ok' for c in health['checks'])
business=json.loads(get('/api/v1/web/business'));assert business['business']=='forward' and business['version']=='1' and business['runtimeReady'] and business['reselectable']
record=json.loads((root/'install/deployment.json').read_text());status=runtime.status(record)
assert all(c['processRunning'] and c['processReady'] for c in status['components'].values())
assert subprocess.check_output(['systemctl','--user','is-enabled','powercommscada-preview.service'],text=True).strip()=='enabled'
summary={'packageId':record['packageId'],'resourceBytesVerified':len(manifest['assets']),'business':business,'health':health,'processes':status,'protectedTablesUnchanged':len(before['tables']),'configurationUnchanged':len(before['config']),'originalActiveSessionsPreserved':True,'verificationSessionRevoked':True,'migration':sql('SELECT MAX(logical_version) FROM powercommscada_schema_migrations'),'autostartEnabled':True}
Path('/tmp/business-update-final.json').write_text(json.dumps(summary,ensure_ascii=False,indent=2)+'\n');print(json.dumps(summary,ensure_ascii=False))
