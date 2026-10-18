"use strict";
// Opt-in disposable IEC104/MySQL/Forward test; never contacts a field device.
const assert=require('node:assert/strict');
const projectId='default-project',revisionId='loop-revision';
const alarmMode=process.env.POWERCOMMSCADA_AUTOMATIC_TRIGGER==='alarm';
let system;
async function admin(context,origin,payload){
 const me=await(await context.request.get(`${origin}/api/v1/auth/me`)).json();
 const response=await context.request.post(`${origin}/api/v1/iam/administration`,{headers:{Origin:origin,'X-CSRF-Token':me.csrfToken},data:{schemaVersion:1,projectId,...payload}});
 assert.equal(response.status(),200,await response.text());return response.json();
}
async function configure({context,origin},targetId){
 system={systemId:'automatic-rules',displayName:'隔离自动场景',nodeId:'',channelId:'',trustMode:'internal_rules',peerIdentity:'scada.rules',enabled:false};
 const created=await admin(context,origin,{operation:'createSystem',system});
 system.enabled=true;await admin(context,origin,{operation:'updateSystem',expectedRowVersion:created.systems[0].rowVersion,system});
 await admin(context,origin,{operation:'createRole',role:{roleId:'automatic-role',name:'隔离自动联动',permissions:['control.request','point.read'],delegablePermissions:[],enabled:true}});
 await admin(context,origin,{operation:'createBinding',binding:{bindingId:'automatic-binding',subjectType:'system',subjectId:system.systemId,roleId:'automatic-role',scopeType:'point',scopeId:'loop-point',validFrom:'',validUntil:'',enabled:true}});
 if(alarmMode){
  const draft=await(await context.request.get(`${origin}/api/v1/alarms/draft?projectId=${projectId}&revisionId=${revisionId}`)).json();
  const me=await(await context.request.get(`${origin}/api/v1/auth/me`)).json();
  const rule={schemaVersion:1,projectId,nodeId:'loop-node',ruleId:'automatic-alarm',ruleVersion:'v1',configRevision:revisionId,pointId:'loop-point',bindingId:'loop-binding',channelId:'loop-channel',kind:'booleanEquals',booleanValue:true,doublePointValue:'on',threshold:0,hysteresis:0,activationDelayMillis:0,recoveryDelayMillis:0};
  const saved=await context.request.put(`${origin}/api/v1/alarms/draft`,{headers:{Origin:origin,'X-CSRF-Token':me.csrfToken},data:{schemaVersion:1,projectId,revisionId,expectedRevisionRowVersion:draft.revisionRowVersion,expectedRuleRowVersion:'0',enabled:true,rule}});assert.equal(saved.status(),200,await saved.text());
 }
 const directory=await(await context.request.get(`${origin}/api/v1/equipment/draft?projectId=${projectId}&revisionId=${revisionId}`)).json();
 const current=await(await context.request.get(`${origin}/api/v1/control/targets?projectId=${projectId}&revisionId=${revisionId}`)).json();
 const equipment=directory.directory.equipment.find(e=>e.pointBindings.some(b=>b.pointId==='loop-point'));assert.ok(equipment);
 const set=current.targetSet;set.targets.find(t=>t.targetId===targetId).equipmentId=equipment.equipmentId;
 set.scenes=[{sceneId:'automatic-vent',name:'点位自动通风',enabled:true,steps:[{targetId,parameter:{type:'none',value:''}}],trigger:{kind:alarmMode?'alarmActivated':'pointBoolean',systemId:system.systemId,nodeId:'loop-node',pointId:'loop-point',bindingId:'loop-binding',ruleId:alarmMode?'automatic-alarm':'',value:alarmMode?'':'true'}}];
 const me=await(await context.request.get(`${origin}/api/v1/auth/me`)).json();
 const saved=await context.request.put(`${origin}/api/v1/control/targets`,{headers:{Origin:origin,'X-CSRF-Token':me.csrfToken},data:{schemaVersion:1,projectId,revisionId,expectedRowVersion:set.rowVersion,expectedRevisionRowVersion:set.revisionRowVersion,operationId:'automatic-scene-config',targetSet:set}});
 assert.equal(saved.status(),200,await saved.text());
}
async function verify({page,context,origin,until,control}){
 const read=async()=>{const response=await context.request.get(`${origin}/api/v1/control/commands?projectId=${projectId}`);assert.equal(response.status(),200);return (await response.json()).commands.filter(c=>c.actor.subjectType==='system');};
 assert.equal((await read()).length,0,'initial baseline must not trigger');
 await control('update',{value:false});await new Promise(r=>setTimeout(r,300));
 await control('update',{value:true});
 const commands=await until(read,rows=>rows.some(c=>c.status==='protocol_completed'),'automatic live edge completes through authenticated Forward',20000);
 assert.equal(commands.length,1);assert.equal(commands[0].actor.actorId,system.systemId);assert.ok(commands[0].commandId.startsWith('s.automatic-vent.'));
 await control('update',{value:true});await new Promise(r=>setTimeout(r,300));assert.equal((await read()).length,1,'unchanged true never retriggers');
 await page.locator('#ops-tab-control').click();const panel=page.locator('#control-runtime-root');
 await panel.getByLabel('控制工程 ID',{exact:true}).fill(projectId);await panel.getByRole('button',{name:'读取工程',exact:true}).click();
 await until(()=>panel.textContent(),text=>text.includes('点位自动通风'),'automatic scene visible in shipped runtime');
 await panel.getByLabel('查询控制命令 ID',{exact:true}).fill(commands[0].commandId);await panel.getByRole('button',{name:'查询命令',exact:true}).click();
 await until(()=>panel.textContent(),text=>text.includes('协议已完成')&&text.includes(commands[0].commandId),'system command decoded in shipped runtime');
 await panel.screenshot({path:alarmMode?'/tmp/powercomm-automatic-alarm-runtime.png':'/tmp/powercomm-automatic-scene-runtime.png'});
 const alarmEvidence=alarmMode?await(await context.request.get(`${origin}/api/v1/alarms/events?projectId=${projectId}&ruleId=automatic-alarm&afterOrdinal=0&limit=100`)).json():null;
 if(alarmMode)assert.ok(alarmEvidence.events.some(e=>e.transition.kind==='activated'));
 require('node:fs').writeFileSync(alarmMode?'/tmp/powercomm-automatic-alarm-evidence.json':'/tmp/powercomm-automatic-scene-evidence.json',JSON.stringify({commands,alarmEvidence},null,2));

 const subjectsResponse=await context.request.get(`${origin}/api/v1/iam/administration?schemaVersion=1&projectId=${projectId}&section=systems`);assert.equal(subjectsResponse.status(),200);const subjects=await subjectsResponse.json();const registered=subjects.systems.find(s=>s.systemId===system.systemId);assert.ok(registered);
 system.enabled=false;await admin(context,origin,{operation:'updateSystem',expectedRowVersion:registered.rowVersion,system});
 await control('update',{value:false});await new Promise(r=>setTimeout(r,300));await control('update',{value:true});await new Promise(r=>setTimeout(r,500));
 assert.equal((await read()).length,1,'revoked system cannot create another command');
 console.log(`Trigger mode: ${alarmMode?'committed alarm activation':'point boolean'}`);
 console.log('PASS: published automatic scene → live false/true edge → current system point grant → authenticated Forward simulation → durable protocol_completed; first true, repeat true, and revoked system do not execute');
}
module.exports={configure,verify};
