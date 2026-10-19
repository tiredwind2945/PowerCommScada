// End-to-end acceptance: actual IEC104 TCP -> independent Forward TLS ->
// SCADA/MySQL -> authorized production clients and monitoring projections.
import fs from 'node:fs';
import path from 'node:path';
import assert from 'node:assert/strict';
import {createEquipmentClient} from '../../../web/features/equipment/client.mjs';
import {createAlarmClient} from '../../../web/features/alarms/client.mjs';
import {createDataClient} from '../../../web/features/data/client.mjs';
import {createControlClient} from '../../../web/features/control/client.mjs';
import {projectAuxiliarySnapshot} from '../../../web/features/auxiliary/projection.mjs';
import {equipmentEventChoices,loadEquipmentEvents,eventRoleLabel} from '../../../web/features/auxiliary/equipment-events.mjs';
import {openTrial,until,writeEvidence} from './session.mjs';
const root=path.resolve(process.argv[2]),session=await openTrial(root),{manifest,api,fetcher,csrfToken}=session;
const {projectId,nodeId}=manifest,revisionId='fire-monitor-readonly-v1';
const points=JSON.parse(fs.readFileSync(path.join(root,'engineering/point-table.json'))),alarms=createAlarmClient({projectId,csrfToken},fetcher);
const beforeSeconds=String(Math.floor(Date.now()/1000)-1),evidence={schemaVersion:1,purpose:'simulation',source:manifest.source,controlEnabled:false};
function scenario(fields={}){const target=path.join(root,'scenario.json'),temporary=target+'.tmp';fs.writeFileSync(temporary,JSON.stringify({mode:'normal',overrides:{},...fields}),{mode:0o600});fs.renameSync(temporary,target);}
const latest=p=>api('/api/v1/realtime/points/latest?'+new URLSearchParams({projectId,nodeId,pointId:p.pointId}));
const point=rtu=>{const result=points.find(p=>p.sourceRtu===rtu);assert.ok(result);return result;};
try{
  const published=await createEquipmentClient({projectId,csrfToken},fetcher).published(),directory=published.directory;
  assert.equal(published.revisionId,revisionId);assert.equal(directory.equipment.length,117);
  assert.deepEqual(directory.auxiliaryPresentation.enabledModules,['fire']);
  await assert.rejects(()=>createControlClient({projectId,csrfToken},fetcher).published(),{status:404,code:'CONTROL_TARGETS_NOT_FOUND'});
  const forwardDir=path.join(root,'forward');
  assert.equal(fs.readdirSync(forwardDir).some(name=>/simulation|protocol.*control/.test(name)),false);
  const history=createDataClient({projectId,purpose:'history'},fetcher),realtime=createDataClient({projectId},fetcher);
  const catalog=[];let afterPointId='';
  do{const page=await realtime.points({projectId,limit:32,...(afterPointId?{afterPointId}:{})});assert.equal(page.activeRevisionId,revisionId);catalog.push(...page.points);afterPointId=page.nextAfterPointId;}while(afterPointId);
  assert.equal(catalog.length,117);const readings={};
  async function projection(){
    for(let i=0;i<catalog.length;i+=32){
      const refs=catalog.slice(i,i+32).map(p=>({nodeId,pointId:p.pointId}));
      const set=await realtime.pointSet(refs,revisionId,catalog);
      for(const entry of set.points)readings[JSON.stringify([entry.nodeId,entry.pointId])]={confirmed:true,state:entry.state};
    }
    return projectAuxiliarySnapshot({directory,revisionId,points:catalog,readings,alarms:[]});
  }
  const modelFor=(model,rtu)=>model.devices.find(d=>d.id===directory.equipment.find(e=>e.pointBindings.some(b=>b.pointId===point(rtu).pointId)).equipmentId);
  scenario();await until(()=>alarms.states(),r=>r.states.length===96&&r.states.every(s=>s.state.synchronized&&!s.state.active));
  const normal=await projection();assert.equal(normal.devices.filter(d=>d.specialized?.current).length,117);
  assert.equal(modelFor(normal,118).specialized.roles.find(r=>r.id==='online').value,'通信正常');
  assert.equal(modelFor(normal,194).specialized.roles.find(r=>r.id==='fire').status,'未配置');
  evidence.currentPoints=117;evidence.alarms=96;evidence.roles={online:1,fire:93,feedback:21,supervisory:2};
  const overrides={'rtu-118':false,'rtu-121':true,'rtu-194':true,'rtu-233':true};scenario({overrides});
  const triggered=['fire-rtu-118','fire-rtu-121','fire-rtu-233'];
  await until(()=>alarms.states(),r=>triggered.every(id=>r.states.some(s=>s.rule.ruleId===id&&s.state.active&&s.state.synchronized)));
  await until(()=>latest(point(194)),v=>v.point.value.value===true);
  const active=await projection();
  assert.equal(modelFor(active,118).specialized.tone,'danger');
  assert.equal(modelFor(active,121).specialized.roles.find(r=>r.id==='fire').value,'火警');
  assert.equal(modelFor(active,194).specialized.roles.find(r=>r.id==='feedback').value,'已反馈');
  assert.equal(modelFor(active,194).specialized.roles.find(r=>r.id==='fire').value,'—');
  assert.equal(modelFor(active,233).specialized.roles.find(r=>r.id==='supervisory').value,'监管报警');
  evidence.triggered=triggered;evidence.feedbackDoesNotImplyFire=true;
  scenario({overrides,qualityOverrides:{'rtu-121':128}});
  const invalid=await until(()=>latest(point(121)),v=>v.point.quality.validity!=='good');
  const unknown=modelFor(await projection(),121).specialized;assert.equal(unknown.current,false);assert.equal(unknown.tone,'unknown');
  evidence.badQuality={quality:invalid.point.quality,display:unknown.status};
  scenario();await until(()=>latest(point(121)),v=>v.point.quality.validity==='good'&&v.point.value.value===false);
  await until(()=>alarms.states(),r=>triggered.every(id=>r.states.some(s=>s.rule.ruleId===id&&!s.state.active&&s.state.synchronized)));
  const range={from:{seconds:beforeSeconds,nanos:0},through:{seconds:String(Math.floor(Date.now()/1000)+2),nanos:0}};
  evidence.events=[];
  for(const rtu of [118,121,194,233]){
    const p=point(rtu),e=directory.equipment.find(e=>e.pointBindings.some(b=>b.pointId===p.pointId)),choice=equipmentEventChoices(e)[0];
    const result=await until(()=>loadEquipmentEvents(history,{projectId,revisionId,choice,range}),r=>!r.unavailable&&r.samples.some(s=>s.event.value.value===true)&&r.samples.some(s=>s.event.value.value===false));
    assert.equal(result.truncated,false);assert.ok(result.samples.every(s=>s.event.sourceTime&&s.event.receivedTime&&s.event.effectiveConfigRevision===revisionId));
    evidence.events.push({rtu,pointId:p.pointId,role:choice.role.id,count:result.samples.length,states:result.samples.map(s=>eventRoleLabel(s,choice,revisionId,result.metadata)),samples:result.samples});
  }
  evidence.recovered=true;
  scenario({offlineChannels:['fire-104']});
  await until(()=>latest(point(121)),v=>v.availability!=='current');
  const disconnected=modelFor(await projection(),121).specialized;assert.equal(disconnected.current,false);assert.equal(disconnected.tone,'unknown');
  evidence.disconnected={display:disconnected.status,treatedAsNormal:false};
  scenario();await until(()=>latest(point(121)),v=>v.availability==='current'&&v.point.quality.validity==='good',60000);
  const restored=await until(projection,m=>m.devices.filter(d=>d.specialized?.current).length===117,60000);assert.equal(restored.devices.length,117);evidence.reconnectedPoints=117;
  assert.doesNotMatch(fs.readFileSync(path.join(root,'simulator.log'),'utf8'),/UNEXPECTED_CONTROL/);
  evidence.unexpectedControlFrames=0;evidence.verifiedAt=new Date().toISOString();
  writeEvidence(root,'acceptance.json',evidence);
  console.log(JSON.stringify({currentPoints:117,alarms:96,triggered:3,recovered:true,soeRoles:evidence.events.map(e=>e.role),badQualityUnknown:true,disconnectUnknown:true,reconnectedPoints:117,unexpectedControlFrames:0}));
}finally{scenario();await session.logout();}
