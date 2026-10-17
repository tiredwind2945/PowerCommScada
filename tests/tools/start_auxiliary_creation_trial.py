#!/usr/bin/env python3
"""Start a private MySQL and SCADA instance, with control and Forward disabled."""
from pathlib import Path
import argparse,hashlib,json,os,secrets,socket,subprocess,time,urllib.request
parser=argparse.ArgumentParser();parser.add_argument('--pdf-environment',type=Path,required=True);parser.add_argument('--runtime-name',default='auxiliary-creation-20261017');args=parser.parse_args()
REPO=Path(__file__).resolve().parents[2];root=REPO/'runtime'/args.runtime_name;root.mkdir(exist_ok=True,parents=True);os.umask(0o077)
def write(name,value):
 p=root/name;p.write_text(json.dumps(value,ensure_ascii=False,indent=2)+'\n');p.chmod(0o600)
def port():
 with socket.socket() as s:s.bind(('127.0.0.1',0));return s.getsockname()[1]
if (root/'ready.json').exists():
 ready=json.loads((root/'ready.json').read_text())
 try:
  with urllib.request.urlopen(ready['origin']+'/api/v1/health',timeout=2) as response:
   if response.status==200:print(json.dumps(ready));raise SystemExit(0)
 except OSError:pass
 raise RuntimeError('Retained instance needs explicit inspection before restart')
if (root/'secrets.json').exists():raise RuntimeError('Partial previous initialization retained for inspection')
c={x:secrets.token_hex(24) for x in ('databasePassword','rootPassword','bootstrapPassword','loginPassword')};c['pepper']=secrets.token_hex(32);c['mysqlPort']=port();c['httpPort']=port();write('secrets.json',c)
mysql_root=Path('/tmp')/('powercommscada-aux-create-'+hashlib.sha256(str(root).encode()).hexdigest()[:12]);mysql_root.mkdir(mode=0o700)
write('mysql-location.json',{'directory':str(mysql_root)})
def launch(command,name,env=None):
 with (root/(name+'.log')).open('ab') as log:return subprocess.Popen([str(x) for x in command],stdout=log,stderr=log,env=env,start_new_session=True)
with (root/'initialize.log').open('wb') as log:subprocess.run(['mysqld','--no-defaults','--initialize-insecure',f'--datadir={mysql_root}/data'],stdout=log,stderr=log,check=True,timeout=60)
mysql=launch(['mysqld','--no-defaults',f'--datadir={mysql_root}/data','--bind-address=127.0.0.1',f'--port={c["mysqlPort"]}','--mysqlx=0','--max-allowed-packet=268435456',f'--socket={mysql_root}/mysql.sock',f'--pid-file={mysql_root}/mysql.pid',f'--log-error={mysql_root}/error.log'],'mysql')
client=['mysql','--no-defaults',f'--socket={mysql_root}/mysql.sock','-uroot']
for _ in range(200):
 if mysql.poll() is not None:raise RuntimeError('Private MySQL stopped; inspect private log')
 if subprocess.run(client+['-e','SELECT 1'],stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL).returncode==0:break
 time.sleep(.2)
else:raise RuntimeError('Private MySQL startup timeout')
sql="ALTER USER 'root'@'localhost' IDENTIFIED BY '"+c['rootPassword']+"';\nCREATE DATABASE powercommscada CHARACTER SET utf8mb4 COLLATE utf8mb4_0900_as_cs;\nCREATE USER 'powercommscada_app'@'127.0.0.1' IDENTIFIED BY '"+c['databasePassword']+"';\nGRANT ALL ON powercommscada.* TO 'powercommscada_app'@'127.0.0.1';\n"
subprocess.run(client,input=sql,text=True,stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL,check=True,timeout=10)
env=os.environ.copy();env.update(POWERCOMMSCADA_MYSQL_PASSWORD=c['databasePassword'],POWERCOMMSCADA_BOOTSTRAP_PASSWORD=c['bootstrapPassword'],POWERCOMMSCADA_IDENTITY_PEPPER_V1=c['pepper'])
with (root/'migration.log').open('wb') as log:subprocess.run([REPO/'.build/linux-scada/server/persistence/adapters/mysql/powercommscada-migrate-mysql','--port',str(c['mysqlPort']),'--backup-confirmed'],env=env,stdout=log,stderr=log,check=True,timeout=60)
origin=f'http://127.0.0.1:{c["httpPort"]}'
config={'schemaVersion':1,'http':{'listenAddress':'127.0.0.1','port':c['httpPort']},'identity':{'enabled':True,'bootstrapDefaultAdministrator':True,'bootstrapInitialPasswordSecretRef':'env:POWERCOMMSCADA_BOOTSTRAP_PASSWORD','allowedOrigins':[origin],'mysql':{'host':'127.0.0.1','port':c['mysqlPort'],'databaseName':'powercommscada','username':'powercommscada_app','passwordSecretRef':'env:POWERCOMMSCADA_MYSQL_PASSWORD','connectOptions':'MYSQL_OPT_CONNECT_TIMEOUT=5;MYSQL_OPT_READ_TIMEOUT=60;MYSQL_OPT_WRITE_TIMEOUT=60'},'passwordPepperSecretRefs':{'identity.password.pepper.v1':'env:POWERCOMMSCADA_IDENTITY_PEPPER_V1'}},'control':{'enabled':False},'forwardIngress':{'enabled':False}}
config['pdfImport']={'enabled':True,'pythonEnvironmentPath':str(args.pdf_environment.resolve()),'workerPath':str(REPO/'server/integration/cad/pdf_structure_worker.py'),'bubblewrapPath':'/usr/bin/bwrap'}
write('server.json',config);server=launch([REPO/'.build/linux-scada/server/app/powercommscada-server','-c',root/'server.json'],'scada',env)
for _ in range(180):
 if server.poll() is not None:raise RuntimeError('SCADA stopped; inspect private log')
 try:
  with urllib.request.urlopen(origin+'/api/v1/health',timeout=2) as response:
   if response.status==200:break
 except OSError:pass
 time.sleep(.25)
else:raise RuntimeError('SCADA startup timeout')
ready={'origin':origin,'projectId':'default-project','controlEnabled':False,'forwardIngressEnabled':False,'mysqlPid':mysql.pid,'serverPid':server.pid};write('ready.json',ready);print(json.dumps(ready))
