from pathlib import Path
import json,time,subprocess,sqlite3
source=Path('/tmp/update-shared-acquisition-stage1.py').read_text().split("if sys.argv[1]=='prepare':")[0];exec(compile(source,'update-functions','exec'))
baseline=json.loads((TASK/'updated.json').read_text())['after']
before=capture();assert before==baseline
activeBefore=set(json.loads((TASK/'active-sessions-before.json').read_text()))
def sessions():return set(sql('SELECT SHA2(session_id,256) FROM powercommscada.iam_sessions WHERE revoked_at IS NULL ORDER BY session_id').decode().split())
assert activeBefore.issubset(sessions())
service('stop');service('start')
deadline=time.monotonic()+75
stable=0
while time.monotonic()<deadline:
 try:
  setting=get('/api/v1/web/business');health=get('/api/v1/health')
  with sqlite3.connect((ROOT/'data/scada/instance.sqlite').as_uri()+'?mode=ro',uri=True) as c:phase=c.execute('SELECT phase FROM instance').fetchone()[0]
  if phase=='running' and health['status']=='ok' and setting.get('runtimeReady') and setting['business']=='auxiliary' and setting['version']=='6':
   stable+=1
   if stable>=3:break
  else:stable=0
 except (OSError,ValueError,AssertionError,http.client.HTTPException):stable=0
 time.sleep(1)
else:raise RuntimeError('Final package restart did not remain healthy')
after=capture();assert after==before
producer=json.loads(sql('SELECT record_bytes FROM powercommscada.history_retention_producers').decode());p=producer['payload']
assert p['state']=='running' and p['lastFailureCode']=='CALCULATED_PRODUCER_PREVIOUS_RUN_UNSEALED' and [p[k] for k in ['nextSequence','retiredThrough','pendingCount','pendingBytes']]==['1','0','0','0']
activeAfter=sessions();assert activeBefore.issubset(activeAfter)
properties=subprocess.check_output(['systemctl','--user','show','powercommscada-preview.service','-p','MainPID','-p','ActiveState','-p','SubState','-p','NRestarts','-p','KillMode','-p','TimeoutStopUSec'],text=True)
serviceInfo=dict(x.split('=',1) for x in properties.splitlines());pid=serviceInfo['MainPID'];children=Path(f'/proc/{pid}/task/{pid}/children').read_text().split();assert len(children)==3
report={'passed':True,'packageId':json.loads((PREFIX/'deployment.json').read_text())['packageId'],'businessSetting':setting,'health':health,'service':serviceInfo,'enabled':subprocess.check_output(['systemctl','--user','is-enabled','powercommscada-preview.service'],text=True).strip(),'children':children,'dataPreserved':before==after,'staticTablesPreserved':len(after['staticTables']),'counts':after['counts'],'existingSessionsPreserved':activeBefore.issubset(activeAfter),'activeSessions':len(activeAfter),'calculationProducer':{'state':p['state'],'nextSequence':p['nextSequence'],'pendingCount':p['pendingCount'],'originalFailureCodeRetained':True},'instance':after['instance'],'databaseUuid':after['databaseUuid'],'configAndForwardHashesPreserved':True,'sharedMysqlProcessPreserved':True}
(TASK/'restart-verified.json').write_text(json.dumps(report,indent=2));print(json.dumps({k:report[k] for k in ['passed','packageId','instance','dataPreserved','staticTablesPreserved','existingSessionsPreserved','activeSessions']}))
