// Real API acceptance against only the private demo created by the runner.
import fs from 'node:fs';
import path from 'node:path';
import assert from 'node:assert/strict';
import {randomUUID} from 'node:crypto';
import {createAlarmClient} from '../../../web/features/alarms/client.mjs';
import {createControlClient} from '../../../web/features/control/client.mjs';
import {moduleFor} from '../../../web/features/auxiliary/model.mjs';
const root=path.resolve(process.argv[2]||'runtime/auxiliary-six-module'),manifest=JSON.parse(fs.readFileSync(path.join(root,'manifest.json'))),access=JSON.parse(fs.readFileSync(path.join(root,'access.json'))),points=JSON.parse(fs.readFileSync(path.join(root,'engineering/point-table.json')));
const projectId=manifest.projectId;let cookie='',csrfToken='';const evidence={};
async function fetcher(url,options={}){return fetch(new URL(url,manifest.origin),{...options,headers:{Origin:manifest.origin,Cookie:cookie,...options.headers},signal:options.signal||AbortSignal.timeout(15000)});}
async function read(url){const r=await fetcher(url);assert.equal(r.status,200,`${url}: ${r.status}`);return r.json();}
async function until(read,check){for(let i=0;i<100;i++){const result=await read();if(check(result))return result;await new Promise(r=>setTimeout(r,300));}throw Error('Timed out waiting for demo acceptance state');}
const login=await fetcher('/api/v1/auth/login',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({schemaVersion:'1',username:access.username,password:access.password})});assert.equal(login.status,200);cookie=login.headers.getSetCookie().find(v=>v.startsWith('__Secure-PowerCommSCADA-Session=')).split(';')[0];csrfToken=(await login.json()).csrfToken;
function scenario(mode){const target=path.join(root,'scenario.json'),temp=target+'.tmp';fs.writeFileSync(temp,JSON.stringify({mode,overrides:{}}),{mode:0o600});fs.renameSync(temp,target);}
try{
  const published=await read('/api/v1/equipment/published?projectId='+projectId);assert.equal(published.projectScheme,'auxiliary');assert.equal(published.directory.equipment.length,33);assert.deepEqual(new Set(published.directory.equipment.map(moduleFor)),new Set(Object.keys(manifest.modules)));
  evidence.equipment=33;evidence.points=points.length;
  const latest=p=>read('/api/v1/realtime/points/latest?'+new URLSearchParams({projectId,nodeId:manifest.nodeId,pointId:p.pointId}));
  const sample=await latest(points.find(p=>p.sourcePointId==='t1.temperature'));assert.equal(sample.availability,'current');assert.ok(sample.point.sourceTime);assert.ok(sample.point.receivedTime);evidence.sample=sample;
  const screens=await read('/api/v1/screens/published?projectId='+projectId);assert.equal(screens.screens.filter(s=>s.screenId.startsWith('aux-')).length,8);evidence.locations=8;
  const alarms=createAlarmClient({projectId,csrfToken},fetcher);scenario('alarm');
  const wanted=['f3.alarm','s1.timeout','sf6.concentration','t2.temperature','l3.fault','level1.level'].map(id=>'alarm-'+id);
  const active=await until(()=>alarms.states(),r=>wanted.every(id=>r.states.some(s=>s.rule.ruleId===id&&s.state.active&&s.state.synchronized)));
  evidence.sixModulesAlarmed=wanted;
  const smoke=active.states.find(s=>s.rule.ruleId==='alarm-f3.alarm'),ackId='ack-'+randomUUID();
  const ack=await until(async()=>{const current=(await alarms.states()).states.find(s=>s.rule.ruleId===smoke.rule.ruleId);assert.equal(current.state.occurrenceId,smoke.state.occurrenceId);try{return await alarms.acknowledge(current.rule.ruleId,current.state.occurrenceId,ackId,current.state.rowVersion);}catch(error){if(error.status!==409)throw error;return null;}},result=>result?.record.state.acknowledged);assert.ok(ack.record.state.active);evidence.acknowledged=true;
  scenario('normal');const recovered=await until(()=>alarms.states(),r=>wanted.every(id=>r.states.some(s=>s.rule.ruleId===id&&!s.state.active&&s.state.synchronized)));assert.ok(recovered.states.find(s=>s.rule.ruleId==='alarm-f3.alarm').state.acknowledged);evidence.sixModulesRecovered=true;
  const transitions=await alarms.events('alarm-f3.alarm');assert.ok(transitions.events.length>=2);evidence.alarmTransitions=transitions.events.length;
  const now=Math.floor(Date.now()/1000),p=points.find(p=>p.sourcePointId==='t1.temperature');
  const history=await read('/api/v1/history/points?'+new URLSearchParams({projectId,pointId:p.pointId,fromSeconds:String(now-600),fromNanos:'0',throughSeconds:String(now+1),throughNanos:'0',limit:'100'}));assert.ok(history.samples.length>0);evidence.historySamples=history.samples.length;
  const control=createControlClient({projectId,csrfToken},fetcher),capability=await until(()=>control.published(),r=>r.runtime.some(t=>t.targetId==='demo-l1-close'&&t.current));
  const target=capability.targetSet.targets.find(t=>t.targetId==='demo-l1-close'),runtime=capability.runtime.find(t=>t.targetId===target.targetId),before=await control.latest(target);
  const commandId='demo-'+randomUUID();await control.create({schemaVersion:1,projectId,commandId,idempotencyKey:commandId,targetId:target.targetId,parameter:{type:'none',value:''},configRevision:capability.targetSet.revisionId,sourceGeneration:runtime.sourceGeneration,deadline:new Date(Date.now()+30000).toISOString()});
  const [completed]=await until(()=>control.commands(commandId),rows=>rows[0]?.status==='protocol_completed');assert.equal(completed.target.executionMode,'simulation');assert.notEqual(completed.status,'feedback_verified');assert.deepEqual((await control.latest(target)).point.value,before.point.value);evidence.control={commandId,status:completed.status,reasonCode:completed.reasonCode,independentTelemetryUnchanged:true};
  const health=await read('/api/v1/health');evidence.pipelineHealth=health.checks.filter(c=>['alarm-pipeline','history-batches','point-checkpoints'].includes(c.name));
  for(const check of evidence.pipelineHealth){assert.equal(check.status,'ok');assert.match(check.detail,/failures=0(?:;|$)/);assert.match(check.detail,/rejected=0(?:;|$)/);}
  fs.writeFileSync(path.join(root,'acceptance.json'),JSON.stringify({verifiedAt:new Date().toISOString(),...evidence},null,2));
  console.log(JSON.stringify({equipment:evidence.equipment,points:evidence.points,locations:evidence.locations,alarmModules:6,recovered:true,historySamples:evidence.historySamples,control:evidence.control},null,2));
}finally{
  scenario('normal');
  await fetcher('/api/v1/auth/logout',{method:'POST',headers:{'Content-Type':'application/json','X-CSRF-Token':csrfToken},body:JSON.stringify({schemaVersion:'1'})});
}
