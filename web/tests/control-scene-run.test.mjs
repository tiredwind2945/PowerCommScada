import test from 'node:test';
import assert from 'node:assert/strict';
import {sceneExecutable,sceneStepComplete,runScene} from '../features/control/scene-run.mjs';
const target=n=>({targetId:`t${n}`,equipmentId:`fan${n}`,nodeId:'node',pointId:`point${n}`,targetBindingId:`binding${n}`,action:'start',parameterType:'none',minimum:'',maximum:'',approvalRequired:false,configRevision:'revision',sourceGeneration:'1',enabled:true,executionMode:'protocol',protocolControl:{schemaVersion:1,kind:'iec104Single',channelId:'channel',commonAddress:1,ioa:500+n,close:true,selectBeforeExecute:true},feedback:{pointId:`feedback${n}`,bindingId:`feedback-binding${n}`,sourceGeneration:'1',expectedValue:true,timeoutMillis:5000}});
const targets=[target(1),target(2)],scene={sceneId:'fans',name:'双风机',enabled:true,steps:targets.map(t=>({targetId:t.targetId,parameter:{type:'none',value:''}}))};
const page={schemaVersion:4,enabled:true,simulationOnly:false,capabilities:{protocolScenes:true,automaticProtocolScenes:false,investigation:true,release:false},targetSet:{revisionId:'revision',targets,scenes:[scene]},runtime:targets.map(t=>({targetId:t.targetId,current:true,configRevision:'revision',sourceGeneration:'1',availableActions:['control.request']}))};
const initial={schemaVersion:1,projectId:'project',sceneId:'fans',runId:'a'.repeat(32),stepIndex:0,configRevision:'revision',deadline:'2026-10-23T10:02:00.000Z',submitted:false};
const complete=t=>({target:t,status:'protocol_completed',reasonCode:'CONTROL_PROTOCOL_FEEDBACK_MATCHED',archived:false,feedbackEvidence:{sample:{value:true}}});
const now=()=>Date.parse('2026-10-23T10:00:00.000Z');
test('protocol scene requires v4 explicit capability, independent feedback, a single node and at most two steps',()=>{
 assert.equal(sceneExecutable(page,scene),true);
 for(const change of [{schemaVersion:3},{capabilities:{...page.capabilities,protocolScenes:false}},{targetSet:{...page.targetSet,targets:[targets[0],{...targets[1],nodeId:'other'}]}},{targetSet:{...page.targetSet,targets:[targets[0],{...targets[1],feedback:undefined}]}},{targetSet:{...page.targetSet,targets:[targets[0],{...targets[1],executionMode:'simulation'}]}}])assert.equal(sceneExecutable({...page,...change},scene),false);
 assert.equal(sceneExecutable(page,{...scene,steps:[...scene.steps,scene.steps[0]]}),false);
 const simulation=targets.map(t=>({...t,executionMode:'simulation',feedback:undefined,protocolControl:undefined}));
 assert.equal(sceneExecutable({...page,schemaVersion:1,capabilities:undefined,targetSet:{...page.targetSet,targets:simulation}},scene),false);
 const legacy={...page,schemaVersion:1,simulationOnly:true,targetSet:{...page.targetSet,targets:simulation}};delete legacy.capabilities;
 assert.equal(sceneExecutable(legacy,scene),true);
});
test('pending protocol acknowledgement polls the original command and advances only after matched feedback',async()=>{
 const calls=[],persisted=[];
 const client={sceneStep:async input=>{calls.push(['post',input.stepIndex]);return input.stepIndex===0?{target:targets[0],status:'sent',reasonCode:'CONTROL_FEEDBACK_PENDING'}:complete(targets[1]);},commands:async id=>{calls.push(['get',id]);return [complete(targets[0])];}};
 const result=await runScene({initial,scene,targets,client,signal:new AbortController().signal,isCurrent:()=>true,persist:value=>{persisted.push({...value});return true;},wait:async()=>{},now});
 assert.equal(result.kind,'completed');assert.deepEqual(calls.map(call=>call[0]),['post','get','post']);assert.deepEqual(calls.filter(call=>call[0]==='post').map(call=>call[1]),[0,1]);
 assert.deepEqual(persisted.map(value=>[value.stepIndex,value.submitted]),[[0,true],[1,false],[1,true]]);
 assert.equal(sceneStepComplete({...complete(targets[0]),reasonCode:'CONTROL_PROTOCOL_COMPLETED'},targets[0]),false);
 assert.equal(sceneStepComplete({...complete(targets[0]),feedbackEvidence:{sample:{value:false}}},targets[0]),false);
 assert.equal(sceneStepComplete({...complete(targets[0]),archived:true},targets[0]),false);
});
test('approval, unknown and rejection stop after the submitted step without requesting its successor',async()=>{
 for(const status of ['awaiting_approval','result_unknown','rejected','cancelled']){
  let posts=0,reads=0;
  const result=await runScene({initial,scene,targets,client:{sceneStep:async()=>{posts++;return {target:targets[0],status};},commands:async()=>{reads++;throw Error('must not poll');}},signal:new AbortController().signal,isCurrent:()=>true,persist:()=>true,now});
  assert.equal(result.kind,'paused');assert.equal(posts,1);assert.equal(reads,0);assert.equal(result.run.submitted,true);
 }
});
test('hidden, refreshed or invalidated page cannot continue after an in-flight feedback read',async()=>{
 for(const phase of ['wait','read']){
  let active=true,posts=0,reads=0;
  const result=await runScene({initial,scene,targets,client:{sceneStep:async()=>{posts++;return {target:targets[0],status:'sent'};},commands:async()=>{reads++;if(phase==='read')active=false;return [complete(targets[0])];}},signal:new AbortController().signal,isCurrent:()=>active,persist:()=>true,wait:async()=>{if(phase==='wait')active=false;},now});
  assert.equal(result.kind,'paused');assert.equal(posts,1);assert.equal(reads,phase==='wait'?0:1);
 }
});
test('recovered submitted step only reads original ID and never repeats uncertain submission',async()=>{
 let posts=0,reads=0;
 const args={initial:{...initial,submitted:true},scene,targets,client:{sceneStep:async()=>{posts++;throw Error('no repeat');},commands:async id=>{reads++;assert.equal(id,`s.fans.${initial.runId}.0`);throw Object.assign(Error('not found'),{status:404});}},signal:new AbortController().signal,isCurrent:()=>true,persist:()=>true,now};
 await assert.rejects(runScene(args),error=>error.status===404);assert.equal(posts,0);assert.equal(reads,1);
 await assert.rejects(runScene({...args,initial,client:{sceneStep:async()=>{posts++;throw Object.assign(Error('unknown'),{status:503});}}}),error=>error.status===503);assert.equal(posts,1);
 assert.equal((await runScene({...args,initial:{...initial,deadline:'2026-10-23T09:59:00.000Z'}})).kind,'expired');
});
