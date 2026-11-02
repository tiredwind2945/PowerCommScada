// The supervisor is restarted by the caller. This script only reads the
// authorized published state and fixed historical window, then saves evidence.
import fs from 'node:fs';
import path from 'node:path';
import assert from 'node:assert/strict';
import {createEquipmentClient} from '../../../web/features/equipment/client.mjs';
import {createAlarmClient} from '../../../web/features/alarms/client.mjs';
import {createDataClient} from '../../../web/features/data/client.mjs';
import {createControlClient} from '../../../web/features/control/client.mjs';
import {historySampleKey} from '../../../web/features/auxiliary/equipment-trends.mjs';
import {openTrial,until,writeEvidence,publishedFixture} from './session.mjs';
import {assertIndependentTimes,SOURCE_TIME_EVIDENCE} from './time-evidence.mjs';

const root=path.resolve(process.argv[2]),phase=process.argv[3];
if(!['before','after'].includes(phase))throw Error('Usage: verify-restart.mjs STATE_DIR before|after');
const session=await openTrial(root),{manifest,api,fetcher,csrfToken}=session,{projectId,nodeId}=manifest;
const revisionId=JSON.parse(fs.readFileSync(path.join(root,'provisioned.json'))).revisionId;
publishedFixture(root,revisionId);
const points=JSON.parse(fs.readFileSync(path.join(root,'engineering/point-table.json'))),history=createDataClient({projectId,purpose:'history'},fetcher),alarms=createAlarmClient({projectId,csrfToken},fetcher);
const latest=p=>api('/api/v1/realtime/points/latest?'+new URLSearchParams({projectId,nodeId,pointId:p.pointId}));
const acknowledgement=item=>({ruleId:item.rule.ruleId,rule:item.rule,occurrenceId:item.state.occurrenceId,acknowledged:item.state.acknowledged,acknowledgementId:item.state.acknowledgementId,acknowledgedBy:item.state.acknowledgedBy,acknowledgedTime:item.state.acknowledgedTime});
function sampleIdentity(sample,source){
  return source==='events'?JSON.stringify([sample.projectId,sample.nodeId,sample.event.eventId]):historySampleKey(sample);
}
async function readHistory(point,range){
  const source=point.type==='single_point'?'events':'realtime';
  const catalog=(await history.points({projectId,exactPointId:point.pointId,expectedActiveRevisionId:revisionId,limit:1})).points[0];
  assert.equal(catalog?.canReadHistory,true);assert.ok(catalog.historySources.includes(source));
  const samples=[],seen=new Set();let after=null,pages=0;
  do{
    const page=await history.history(point.pointId,source,range,after,undefined,100);assert.ok(++pages<=20,'Restart evidence exceeds the explicit 2000-sample point budget');
    for(const sample of page.samples){
      const key=sampleIdentity(sample,source);assert.equal(seen.has(key),false,'Duplicate complete sample identity');seen.add(key);
      assert.equal(sample.nodeId,nodeId);assert.ok(sample.point.sourceTime);assert.ok(sample.point.receivedTime);assert.match(sample.point.sourceGeneration,/^[0-9]+$/);
      assert.equal(sample.point.pointId,point.pointId);assert.equal(sample.point.channelId,point.channelId);assert.equal(sample.point.bindingId,point.iec104Inputs[0].bindingId);
      assertIndependentTimes(sample.point,point.typeId,manifest);
      samples.push(sample);
    }
    after=page.nextAfter;if(!page.truncated)break;assert.ok(after);
  }while(after);
  const afterCatalog=(await history.points({projectId,exactPointId:point.pointId,expectedActiveRevisionId:revisionId,limit:1})).points[0];assert.deepEqual(afterCatalog,catalog);
  assert.ok(samples.length>0,'Expected nonempty persisted history for every specialized signal');
  return {pointId:point.pointId,sourcePointId:point.sourcePointId,source,identities:samples.map(s=>sampleIdentity(s,source)),samples};
}
try{
  assert.equal(points.length,38);const published=await createEquipmentClient({projectId,csrfToken},fetcher).published();assert.equal(published.revisionId,revisionId);assert.equal(published.directory.equipment.length,9);
  const previous=phase==='after'?JSON.parse(fs.readFileSync(path.join(root,'restart-before.json'))):null;
  if(previous){assert.equal(previous.schemaVersion,1);assert.equal(previous.scenarioProfile,'specialized-monitoring');assert.equal(previous.revisionId,revisionId);assert.equal(previous.projectId,projectId);assert.equal(previous.history.length,38);}
  const evidence=phase==='before'?JSON.parse(fs.readFileSync(path.join(root,'acceptance.json'))):null;
  if(evidence){assert.equal(evidence.currentPoints,38);assert.equal(evidence.acknowledgements.length,17);assert.equal(evidence.events.length,19);assert.equal(evidence.trends.flatMap(t=>t.roles).length,19);}
  const oldTimes=evidence?.events.flatMap(e=>e.samples.map(s=>BigInt(s.event.receivedTime.seconds)))||[];
  const now=Date.now(),range=previous?.range||{from:{seconds:String(oldTimes.reduce((a,b)=>a<b?a:b)-1n),nanos:0},through:{seconds:String(Math.floor(now/1000)),nanos:now%1000*1000000}};
  const current=[];
  for(const point of points){
    const state=await until(()=>latest(point),v=>v.availability==='current'&&v.configRevision===revisionId&&v.point.quality.validity==='good'&&v.point.value.value===point.value,60000);
    assert.equal(state.point.channelId,point.channelId);assert.equal(state.point.bindingId,point.iec104Inputs[0].bindingId);assert.ok(state.point.sourceTime&&state.point.receivedTime);assertIndependentTimes(state.point,point.typeId,manifest);current.push({sourcePointId:point.sourcePointId,state});
  }
  const states=await until(()=>alarms.states(),r=>r.states.length===17&&r.states.every(s=>s.state.synchronized&&!s.state.active&&s.state.acknowledged),60000);
  const acknowledgements=states.states.map(acknowledgement).sort((a,b)=>a.ruleId.localeCompare(b.ruleId));
  if(previous)assert.deepEqual(acknowledgements,previous.acknowledgements,'Restart must preserve the original occurrence and human acknowledgement evidence');
  const records=[];
  for(const point of points){
    const result=await readHistory(point,range);
    if(previous){const before=previous.history.find(p=>p.pointId===point.pointId);assert.ok(before);assert.deepEqual(result,before,'Old historical window changed, lost or duplicated records across restart');}
    records.push(result);
  }
  await assert.rejects(()=>createControlClient({projectId,csrfToken},fetcher).published(),{status:404,code:'CONTROL_TARGETS_NOT_FOUND'});
  const journalFiles=fs.readdirSync(path.join(root,'forward')).filter(name=>/simulation|protocol.*control/.test(name));assert.deepEqual(journalFiles,[]);
  assert.doesNotMatch(fs.readFileSync(path.join(root,'simulator.log'),'utf8'),/UNEXPECTED_CONTROL|COMMAND_FRAME/);
  const result={schemaVersion:1,scenarioProfile:'specialized-monitoring',purpose:'simulation',readOnly:true,phase,projectId,nodeId,revisionId,range,history:records,acknowledgements,currentPoints:38,current,booleanHistoryPoints:19,analogHistoryPoints:19,independentSourceTime:SOURCE_TIME_EVIDENCE,controlTargets:0,controlJournals:0,controlFrames:0,verifiedAt:new Date().toISOString()};
  if(previous){result.originalEvidenceVerified=true;result.originalSampleCount=records.reduce((n,p)=>n+p.samples.length,0);}
  writeEvidence(root,'restart-'+phase+'.json',result);
  console.log(JSON.stringify({phase,currentPoints:38,historyPoints:38,originalSamples:records.reduce((n,p)=>n+p.samples.length,0),preservedAcknowledgements:acknowledgements.length,oldWindowPreserved:phase==='after',controlFrames:0}));
}finally{await session.logout();}
