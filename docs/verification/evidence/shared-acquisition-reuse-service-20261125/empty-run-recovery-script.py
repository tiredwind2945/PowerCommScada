import json,os,sys,time,subprocess,uuid,hashlib,sqlite3
from pathlib import Path
sys.dont_write_bytecode=True
source=Path('/tmp/update-shared-acquisition-stage1.py').read_text().split("if sys.argv[1]=='prepare':")[0]
exec(compile(source,'update-functions','exec'))
import managed_mysql

def validated(record):
 assert record['recordType']=='producer' and record['recordId']=='calculated-history'
 p=record['payload']
 assert p['state']=='interrupted' and p['unclean'] is True
 assert p['lastFailureCode']=='CALCULATED_PRODUCER_PREVIOUS_RUN_UNSEALED'
 assert [p[k] for k in ['nextSequence','retiredThrough','pendingCount','pendingBytes']]==['1','0','0','0']
 assert int(record['rowVersion'])>0
 result=json.loads(json.dumps(record));result['rowVersion']=str(int(record['rowVersion'])+1)
 result['payload']['state']='sealed';result['payload']['unclean']=False
 # Keep the failure code, original run identity, all watermarks and counters.
 return result

def checks():
 old=json.loads(sql('SELECT record_bytes FROM powercommscada.history_retention_producers').decode());validated(old)
 tables=['logical_points','project_revisions','project_calculation_configs','project_calculation_operations','project_publication_tasks','project_publication_batches','project_node_runtime_artifacts','project_engineering_operations','history_retention_producer_inputs','calculated_history_samples']
 assert all(int(sql('SELECT COUNT(*) FROM powercommscada.`'+t+'`').decode())==0 for t in tables)
 baseline=json.loads((TASK/'prepared.json').read_text())['before'];assert capture()==baseline
 return old,tables

def write_private(path,value):
 with path.open('x') as f:f.write(json.dumps(value,indent=2));f.flush();os.fsync(f.fileno())
 path.chmod(0o600)

if len(sys.argv)>1 and sys.argv[1]=='test':
 good={'recordType':'producer','recordId':'calculated-history','rowVersion':'7','payload':{'state':'interrupted','unclean':True,'lastFailureCode':'CALCULATED_PRODUCER_PREVIOUS_RUN_UNSEALED','nextSequence':'1','retiredThrough':'0','pendingCount':'0','pendingBytes':'0'}}
 out=validated(good);assert out['rowVersion']=='8' and out['payload']['unclean'] is False and out['payload']['lastFailureCode']==good['payload']['lastFailureCode']
 for patch in [{'nextSequence':'2'},{'retiredThrough':'1'},{'pendingCount':'1'},{'pendingBytes':'1'},{'state':'running'},{'unclean':False},{'lastFailureCode':'SIMULATED_RAM_LOSS'}]:
  wrong=json.loads(json.dumps(good));wrong['payload'].update(patch)
  try:validated(wrong)
  except AssertionError:continue
  raise RuntimeError('Invalid state accepted')
 print('pristine empty-run validation: 8 cases passed');raise SystemExit(0)

old,tables=checks();operation=str(uuid.uuid4());evidence=ROOT/'control'/('empty-run-recovery-'+operation);evidence.mkdir(mode=0o700)
write_private(evidence/'intent.json',{'operationId':operation,'reason':'Repair update-triggered interruption of a never-configured, never-accepted empty calculation run','before':old,'proof':{'baselineHealthWasOk':True,'counts':{t:0 for t in tables},'all47StaticTableDigestsMatch':True,'instanceId':'03325fc7-9468-4700-b991-318787f7558f','serverUuid':'d56643da-e8ad-11f1-98e4-48ea624ba0e3'}})
# Local wrapper only: SIGTERM the supervisor; let it drain the platform and stop
# its private MySQL. The final cgroup cleanup remains available after 75 seconds.
drop=Path('/home/epacs/.config/systemd/user/powercommscada-preview.service.d/ordered-stop.conf');drop.parent.mkdir(exist_ok=True)
if drop.exists():raise RuntimeError('Unexpected existing stop override')
drop.write_text('[Service]\nKillMode=mixed\nTimeoutStopSec=75s\n');drop.chmod(0o644)
subprocess.run(['systemctl','--user','daemon-reload'],check=True,timeout=20)
service('stop');assert subprocess.run(['systemctl','--user','is-active','powercommscada-preview.service'],capture_output=True).returncode!=0
# Start only the bound existing private server, without the application or TCP.
data=ROOT/'data/scada/mysql';admin=ROOT/'data/scada/mysql-control/admin.cnf'
assert not (data/'mysql.pid').exists(),'Private MySQL did not stop normally'
process=managed_mysql.start('/usr/sbin/mysqld',data,37761,defaults=admin,networking=False)
try:
 current=json.loads(sql('SELECT record_bytes FROM powercommscada.history_retention_producers').decode());assert current['payload']['runId']==old['payload']['runId']
 after=validated(current);raw=sql('SELECT HEX(record_bytes) FROM powercommscada.history_retention_producers').decode().strip()
 assert int(current['rowVersion'])>=int(old['rowVersion'])
 payload=json.dumps(after,separators=(',',':'),sort_keys=True).encode().hex();predicates=' AND '.join('NOT EXISTS(SELECT 1 FROM powercommscada.`'+t+'` LIMIT 1)' for t in tables)
 stmt="START TRANSACTION; UPDATE powercommscada.history_retention_producers SET row_version="+after['rowVersion']+",producer_state='sealed',record_bytes=UNHEX('"+payload+"') WHERE producer_id='calculated-history' AND row_version="+current['rowVersion']+" AND HEX(record_bytes)='"+raw+"' AND "+predicates+"; SELECT ROW_COUNT(); COMMIT;"
 result=sql(stmt).decode().strip();assert result=='1','Empty-run CAS refused'
 readback=json.loads(sql('SELECT record_bytes FROM powercommscada.history_retention_producers').decode());assert readback==after
 write_private(evidence/'completed.json',{'operationId':operation,'beforeOffline':current,'after':after,'rowsChanged':1,'businessDataChanged':False,'failureCodeRetained':True})
finally:
 managed_mysql.stop(process,'mysql',data,admin)
service('start')
(TASK/'empty-run-recovery.json').write_text(json.dumps({'operationId':operation,'evidence':str(evidence),'orderedStopDropIn':str(drop),'failureCodeRetained':True,'businessDataChanged':False},indent=2))
print('Empty never-accepted run recovered with original failure evidence retained; ordered stop enabled')
