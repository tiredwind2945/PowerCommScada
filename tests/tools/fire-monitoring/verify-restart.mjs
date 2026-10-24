// Read-only comparison around an explicit supervisor restart. It never injects
// telemetry, acknowledges alarms, republishes, or reconstructs missing history.
import fs from 'node:fs';
import path from 'node:path';
import assert from 'node:assert/strict';
import {createEquipmentClient} from '../../../web/features/equipment/client.mjs';
import {createAlarmClient} from '../../../web/features/alarms/client.mjs';
import {createDataClient} from '../../../web/features/data/client.mjs';
import {createControlClient} from '../../../web/features/control/client.mjs';
import {openTrial,until,writeEvidence} from './session.mjs';

const root=path.resolve(process.argv[2]),phase=process.argv[3];
assert.ok(['before','after'].includes(phase),'Usage: verify-restart.mjs STATE_DIR before|after');
const session=await openTrial(root),{manifest,api,fetcher,csrfToken}=session,{projectId,nodeId}=manifest;
const revisionId='fire-monitor-readonly-v1',read=name=>JSON.parse(fs.readFileSync(path.join(root,name)));
const points=read('engineering/point-table.json'),acceptance=read('acceptance.json');
const data=createDataClient({projectId,purpose:'history'},fetcher),alarms=createAlarmClient({projectId,csrfToken},fetcher);
try{
  assert.equal(points.length,117);assert.equal(acceptance.currentPoints,117);assert.equal(acceptance.unexpectedControlFrames,0);
  const published=await createEquipmentClient({projectId,csrfToken},fetcher).published();
  assert.equal(published.revisionId,revisionId);assert.equal(published.directory.equipment.length,117);
  const previous=phase==='after'?read('restart-before.json'):null;
  const times=acceptance.events.flatMap(item=>item.samples.map(sample=>BigInt(sample.event.receivedTime.seconds)));
  assert.ok(times.length>0,'Restart requires the original nonempty accepted event window');
  const now=Date.now(),range=previous?.range||{from:{seconds:String(times.reduce((a,b)=>a<b?a:b)-1n),nanos:0},through:{seconds:String(Math.floor(now/1000)),nanos:now%1000*1000000}};
  const current=[];
  for(const p of points){
    const state=await until(()=>api('/api/v1/realtime/points/latest?'+new URLSearchParams({projectId,nodeId,pointId:p.pointId})),
      value=>value.availability==='current'&&value.configRevision===revisionId&&value.point.quality.validity==='good'&&value.point.value.value===p.value,60000);
    assert.equal(state.point.channelId,'fire-104');assert.equal(state.point.bindingId,p.iec104Inputs[0].bindingId);
    assert.ok(state.point.sourceTime&&state.point.receivedTime,'Both original clocks are present');current.push({pointId:p.pointId,state});
  }
  const history=[];
  for(const accepted of acceptance.events){
    const samples=[],identities=new Set();let after=null,pages=0;
    do{
      const page=await data.history(accepted.pointId,'events',range,after,undefined,100);
      assert.ok(++pages<=20,'Fixed window exceeds the explicit 2000-event point budget');
      for(const sample of page.samples){const identity=JSON.stringify([sample.projectId,sample.nodeId,sample.event.eventId]);
        assert.equal(identities.has(identity),false,'Original event identity must not duplicate after restart');identities.add(identity);
        assert.equal(sample.nodeId,nodeId);assert.equal(sample.event.effectiveConfigRevision,revisionId);
        assert.ok(sample.event.sourceTime&&sample.event.receivedTime);samples.push(sample);}
      after=page.nextAfter;if(!page.truncated)break;assert.ok(after);
    }while(after);
    assert.ok(samples.length>0,'Never seed missing old history after restart');
    const result={pointId:accepted.pointId,identities:[...identities],samples};
    if(previous)assert.deepEqual(result,previous.history.find(row=>row.pointId===accepted.pointId),'The fixed old SOE identities, raw values, dual times and quality remain exact');
    history.push(result);
  }
  const states=await until(()=>alarms.states(),body=>body.states.length===96&&body.states.every(row=>row.state.synchronized&&!row.state.active),60000);
  const confirmations=states.states.filter(row=>row.state.occurrenceId).map(row=>({ruleId:row.rule.ruleId,occurrenceId:row.state.occurrenceId,
    acknowledged:row.state.acknowledged,acknowledgementId:row.state.acknowledgementId,acknowledgedBy:row.state.acknowledgedBy,acknowledgedTime:row.state.acknowledgedTime})).sort((a,b)=>a.ruleId.localeCompare(b.ruleId));
  if(previous)assert.deepEqual(confirmations,previous.confirmations,'Existing human acknowledgement identity is never reset by restart');
  await assert.rejects(()=>createControlClient({projectId,csrfToken},fetcher).published(),{status:404,code:'CONTROL_TARGETS_NOT_FOUND'});
  assert.deepEqual(fs.readdirSync(path.join(root,'forward')).filter(name=>/simulation|protocol.*control/.test(name)),[]);
  assert.doesNotMatch(fs.readFileSync(path.join(root,'simulator.log'),'utf8'),/UNEXPECTED_CONTROL|COMMAND_FRAME|CONTROL_FRAME/);
  const result={schemaVersion:1,scenarioProfile:'fire-monitoring',purpose:'simulation',readOnly:true,phase,projectId,nodeId,revisionId,range,
    currentPoints:117,current,history,confirmations,controlFrames:0,verifiedAt:new Date().toISOString()};
  if(previous){result.originalEvidenceVerified=true;result.originalSampleCount=history.reduce((sum,row)=>sum+row.samples.length,0);}
  writeEvidence(root,'restart-'+phase+'.json',result);console.log(JSON.stringify({phase,currentPoints:117,historyPoints:history.length,oldWindowPreserved:phase==='after',controlFrames:0}));
}finally{await session.logout();}
