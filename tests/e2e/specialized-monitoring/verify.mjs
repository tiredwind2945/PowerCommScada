// Real IEC104 -> independent Forward TLS -> SCADA/MySQL -> production clients.
// This fixture changes only simulated telemetry, never sends device commands.
import fs from 'node:fs';
import path from 'node:path';
import assert from 'node:assert/strict';
import {randomUUID} from 'node:crypto';
import {createEquipmentClient} from '../../../web/features/equipment/client.mjs';
import {createAlarmClient} from '../../../web/features/alarms/client.mjs';
import {createDataClient} from '../../../web/features/data/client.mjs';
import {createControlClient} from '../../../web/features/control/client.mjs';
import {projectAuxiliarySnapshot} from '../../../web/features/auxiliary/projection.mjs';
import {equipmentEventChoices,loadEquipmentEvents,eventRoleLabel} from '../../../web/features/auxiliary/equipment-events.mjs';
import {loadEquipmentEventComparison} from '../../../web/features/auxiliary/equipment-event-comparison.mjs';
import {equipmentTrendChoices,loadEquipmentTrends} from '../../../web/features/auxiliary/equipment-trends.mjs';
import {openTrial,until,writeEvidence,publishedFixture} from './session.mjs';
import {assertIndependentTimes,SOURCE_TIME_EVIDENCE} from './time-evidence.mjs';
const root=path.resolve(process.argv[2]),session=await openTrial(root),{manifest,api,fetcher,csrfToken}=session;
const {projectId,nodeId}=manifest,points=JSON.parse(fs.readFileSync(path.join(root,'engineering/point-table.json')));
const revisionId=JSON.parse(fs.readFileSync(path.join(root,'provisioned.json'))).revisionId;publishedFixture(root,revisionId);
const alarms=createAlarmClient({projectId,csrfToken},fetcher),history=createDataClient({projectId,purpose:'history'},fetcher),realtime=createDataClient({projectId},fetcher);
const beforeSeconds=String(Math.floor(Date.now()/1000)-1),evidence={schemaVersion:1,scenarioProfile:'specialized-monitoring',purpose:'simulation',readOnly:true,source:manifest.source,controlEnabled:false};
const scenario=(fields={})=>writeEvidence(root,'scenario.json',{mode:'normal',overrides:{},...fields});
const latest=p=>api('/api/v1/realtime/points/latest?'+new URLSearchParams({projectId,nodeId,pointId:p.pointId}));
async function allLatest(){
  const rows=[];for(let i=0;i<points.length;i+=8)rows.push(...await Promise.all(points.slice(i,i+8).map(async p=>({sourcePointId:p.sourcePointId,state:await latest(p)}))));return rows;
}
const valueOf=row=>row.state.point.value.value;
const validCurrent=row=>row.state.availability==='current'&&row.state.configRevision===revisionId&&row.state.point.quality.validity==='good';
const sourceFor=row=>points.find(p=>p.sourcePointId===row.sourcePointId);
function assertSource(row){
  const p=sourceFor(row),state=row.state;
  assert.equal(state.nodeId,nodeId);assert.equal(state.projectId,projectId);assert.equal(state.configRevision,revisionId);
  assert.equal(state.point.pointId,p.pointId);assert.equal(state.point.channelId,p.channelId);assert.equal(state.point.bindingId,p.iec104Inputs[0].bindingId);
  assert.equal(state.point.value.kind,p.type==='single_point'?'singlePoint':'float64');
  assert.ok(state.point.sourceTime,'Original source time must be available for TI30/TI36');assert.ok(state.point.receivedTime);
  assert.equal(typeof state.point.sourceTime.seconds,'string');assert.equal(typeof state.point.receivedTime.seconds,'string');
  assertIndependentTimes(state.point,p.typeId,manifest);
}
const range=()=>({from:{seconds:beforeSeconds,nanos:0},through:{seconds:String(Math.floor(Date.now()/1000)+2),nanos:0}});
try{
  assert.equal(points.length,38);assert.equal(points.filter(p=>p.type==='single_point').length,19);
  for(const p of points){const frozen=manifest.points.find(source=>source.sourcePointId===p.sourcePointId);assert.ok(frozen?.historyPolicy);assert.deepEqual(p.historyPolicy,frozen.historyPolicy);}
  const published=await createEquipmentClient({projectId,csrfToken},fetcher).published(),directory=published.directory;
  assert.equal(published.revisionId,revisionId);assert.equal(directory.equipment.length,9);
  assert.deepEqual(directory.auxiliaryPresentation.enabledModules,['security','monitoring','power']);
  await assert.rejects(()=>createControlClient({projectId,csrfToken},fetcher).published(),{status:404,code:'CONTROL_TARGETS_NOT_FOUND'});
  const forwardDir=path.join(root,'forward');assert.equal(fs.readdirSync(forwardDir).some(name=>/simulation|protocol.*control/.test(name)),false);
  const runtimeCatalog=[];let afterPointId='';
  do{const page=await realtime.points({projectId,limit:32,...(afterPointId?{afterPointId}:{})});assert.equal(page.activeRevisionId,revisionId);runtimeCatalog.push(...page.points);afterPointId=page.nextAfterPointId;}while(afterPointId);
  assert.equal(runtimeCatalog.length,38);
  for(const p of points){const metadata=runtimeCatalog.find(point=>point.pointId===p.pointId);assert.ok(metadata?.canReadHistory);assert.deepEqual(metadata.historySources,[p.type==='single_point'?'events':'realtime'],'Every signal must advertise its actually published history source');}
  const readings={};const readGroups=[];
  async function projection(){
    for(let i=0;i<runtimeCatalog.length;i+=32){
      const refs=runtimeCatalog.slice(i,i+32).map(p=>({nodeId,pointId:p.pointId}));
      const set=await realtime.pointSet(refs,revisionId,runtimeCatalog);readGroups.push(refs.length);
      for(const entry of set.points)readings[JSON.stringify([entry.nodeId,entry.pointId])]={confirmed:true,state:entry.state};
    }
    return projectAuxiliarySnapshot({directory,revisionId,points:runtimeCatalog,readings,alarms:[]});
  }
  scenario();
  await until(()=>alarms.states(),r=>r.states.length===17&&r.states.every(s=>s.state.synchronized&&!s.state.active));
  const normal=await until(allLatest,rows=>rows.every(row=>validCurrent(row)&&valueOf(row)===sourceFor(row).value));normal.forEach(assertSource);
  const model=await projection();assert.equal(model.devices.filter(d=>d.specialized?.current).length,9);
  const unconfigured=[];
  for(const [profileId,roleId] of [['arrester','dischargeCount'],['breaker','operationCount']]){
    const device=model.devices.find(d=>d.specialized?.profileId===profileId),role=device.specialized.roles.find(r=>r.id===roleId);
    assert.equal(role.configured,false);assert.equal(role.status,'未配置');assert.equal(role.value,'—');unconfigured.push({profileId,roleId,status:role.status});
  }
  evidence.normal=normal;evidence.unconfigured=unconfigured;evidence.booleanPoints=19;evidence.analogPoints=19;evidence.currentPoints=38;evidence.devices=9;
  const overrides=Object.fromEntries(points.map(p=>[p.sourcePointId,p.alternateValue]));scenario({overrides});
  const alternate=await until(allLatest,rows=>rows.every(row=>validCurrent(row)&&valueOf(row)===sourceFor(row).alternateValue));alternate.forEach(assertSource);evidence.alternate=alternate;
  const active=await until(()=>alarms.states(),r=>r.states.length===17&&r.states.every(s=>s.state.synchronized&&s.state.active));
  evidence.activeAlarms=active.states;evidence.acknowledgements=[];
  for(const item of active.states){
    const acknowledgementId='spec-ack-'+randomUUID();
    const receipt=await until(async()=>{
      const current=(await alarms.states()).states.find(s=>s.rule.ruleId===item.rule.ruleId);assert.equal(current.state.occurrenceId,item.state.occurrenceId);
      try{return await alarms.acknowledge(current.rule.ruleId,current.state.occurrenceId,acknowledgementId,current.state.rowVersion);}catch(error){if(error.status!==409)throw error;return null;}
    },result=>result?.record.state.acknowledged);
    assert.equal(receipt.record.state.acknowledged,true);evidence.acknowledgements.push(receipt);
  }
  assert.equal(evidence.acknowledgements.length,17);
  const qualityOverrides=Object.fromEntries(points.map(p=>[p.sourcePointId,128]));scenario({overrides,qualityOverrides});
  const invalid=await until(allLatest,rows=>rows.every(row=>row.state.point.quality.validity!=='good'));invalid.forEach(assertSource);evidence.badQuality=invalid;
  const unknown=await projection();assert.ok(unknown.devices.every(d=>!d.specialized.current&&d.specialized.tone==='unknown'));
  evidence.badQualityDevicesUnknown=9;
  scenario();
  const recovered=await until(allLatest,rows=>rows.every(row=>validCurrent(row)&&valueOf(row)===sourceFor(row).value));recovered.forEach(assertSource);evidence.recovered=recovered;
  const inactive=await until(()=>alarms.states(),r=>r.states.length===17&&r.states.every(s=>s.state.synchronized&&!s.state.active&&s.state.acknowledged));
  evidence.recoveredAlarms=inactive.states;
  evidence.events=[];
  for(const p of points.filter(p=>p.type==='single_point')){
    const device=directory.equipment.find(e=>e.pointBindings.some(b=>b.pointId===p.pointId)),choice=equipmentEventChoices(device).find(c=>c.pointId===p.pointId);
    assert.ok(choice);const selectedRange=range();
    const result=await until(()=>loadEquipmentEvents(history,{projectId,revisionId,choice,range:selectedRange}),r=>!r.unavailable&&r.samples.some(s=>s.event.value.value===true)&&r.samples.some(s=>s.event.value.value===false)&&r.samples.some(s=>s.event.quality.validity!=='good'));
    assert.equal(result.truncated,false);assert.ok(result.samples.every(s=>s.event.sourceTime&&s.event.receivedTime&&s.event.effectiveConfigRevision===revisionId));
    for(const sample of result.samples)assertIndependentTimes(sample.event,p.typeId,manifest);
    const live=result.samples.find(s=>s.event.quality.validity==='good');assert.match(eventRoleLabel(live,choice,revisionId,result.metadata),/^当时状态：/);
    assert.equal(eventRoleLabel({...live,event:{...live.event,effectiveConfigRevision:'old-specialized-revision'}},choice,revisionId,result.metadata),'历史修订或来源，仅展示原值');
    evidence.events.push({sourcePointId:p.sourcePointId,role:choice.role.id,activeValue:choice.activeValue,count:result.samples.length,samples:result.samples});
  }
  evidence.comparisons=[];
  for(const profileId of ['intrusion','access']){
    const device=directory.equipment.find(e=>e.auxiliaryMonitoring.profileId===profileId),choices=equipmentEventChoices(device).slice(0,4),result=await loadEquipmentEventComparison(history,{projectId,revisionId,choices,range:range()});
    assert.equal(choices.length,4);assert.equal(result.limitPerPoint,25);assert.ok(result.coverage.every(c=>c.count>=2));assert.ok(result.rows.length<=100);assert.equal(result.truncated,false);
    evidence.comparisons.push({profileId,...result});
  }
  evidence.trends=[];
  for(const device of directory.equipment.filter(e=>equipmentTrendChoices(e).length)){
    const choices=equipmentTrendChoices(device);assert.ok(choices.length<=4);const selectedRange=range();
    const result=await until(()=>loadEquipmentTrends(history,{projectId,revisionId,choices,range:selectedRange}),r=>r.series.every(series=>{
      const p=points.find(p=>p.pointId===series.pointId);return series.samples.some(s=>s.point.value.value===p.value)&&series.samples.some(s=>s.point.value.value===p.alternateValue)&&series.samples.some(s=>s.point.quality.validity!=='good');
    }));
    assert.equal(result.series.reduce((n,s)=>n+s.samples.length,0)<=100,true);assert.ok(result.series.every(s=>!s.truncated&&s.samples.every(s=>s.point.sourceTime&&s.point.receivedTime)));
    for(const series of result.series){const p=points.find(p=>p.pointId===series.pointId);assert.ok(p);for(const sample of series.samples)assertIndependentTimes(sample.point,p.typeId,manifest);}
    evidence.trends.push({equipmentId:device.equipmentId,profileId:device.auxiliaryMonitoring.profileId,roles:choices.map(c=>({role:c.role.id,pointId:c.pointId,unit:c.unit})),...result});
  }
  assert.equal(evidence.trends.flatMap(t=>t.roles).length,19);
  evidence.disconnects=[];
  for(const channel of manifest.channels){
    scenario({offlineChannels:[channel.channelId]});
    const disconnected=await until(allLatest,rows=>rows.filter(row=>sourceFor(row).channelId===channel.channelId).every(row=>row.state.availability!=='current'));
    const disconnectedModel=await projection(),affected=directory.equipment.filter(e=>e.pointBindings.some(b=>points.some(p=>p.pointId===b.pointId&&p.channelId===channel.channelId)));
    for(const device of affected){const projected=disconnectedModel.devices.find(d=>d.id===device.equipmentId);assert.equal(projected.specialized.current,false);assert.equal(projected.specialized.tone,'unknown');}
    scenario();const reconnected=await until(allLatest,rows=>rows.every(validCurrent),60000);reconnected.forEach(assertSource);
    evidence.disconnects.push({channelId:channel.channelId,affectedEquipmentIds:affected.map(e=>e.equipmentId),disconnected,reconnected});
  }
  const restored=await until(projection,m=>m.devices.filter(d=>d.specialized?.current).length===9,60000);assert.equal(restored.devices.length,9);
  assert.ok(readGroups.includes(32)&&readGroups.includes(6));evidence.pointSetGroupSizes=[32,6];
  assert.doesNotMatch(fs.readFileSync(path.join(root,'simulator.log'),'utf8'),/UNEXPECTED_CONTROL|COMMAND_FRAME/);
  const statisticsFile=path.join(root,'simulator-statistics.json');
  if(fs.existsSync(statisticsFile)){evidence.simulatorStatistics=JSON.parse(fs.readFileSync(statisticsFile));assert.equal(evidence.simulatorStatistics.controlFrames,0);}
  evidence.independentSourceTime=SOURCE_TIME_EVIDENCE;
  evidence.controlTargets=0;evidence.controlJournals=0;evidence.unexpectedControlFrames=0;evidence.reconnectedPoints=38;evidence.verifiedAt=new Date().toISOString();
  writeEvidence(root,'acceptance.json',evidence);
  console.log(JSON.stringify({currentPoints:38,devices:9,alarms:17,acknowledged:17,soePoints:evidence.events.length,trendPoints:evidence.trends.flatMap(t=>t.roles).length,qualityPoints:invalid.length,disconnectedChannels:3,readGroups:[32,6],unexpectedControlFrames:0}));
}finally{scenario();await session.logout();}
