import test from 'node:test';import assert from 'node:assert/strict';
import {validateTarget,validateCommand,supportsControlMode,canRequestControl,commandActions} from '../features/control/model.mjs';
import {commandStatusLabel,resultLabel,feedbackPolicyLabel,feedbackResultNotice} from '../features/control/presentation.mjs';
const t={targetId:'t',equipmentId:'fan',nodeId:'n',pointId:'p',targetBindingId:'b',configRevision:'r',sourceGeneration:'1',enabled:true,executionMode:'simulation',action:'start',parameterType:'none',minimum:'',maximum:'',approvalRequired:true};
const f={pointId:'feedback',bindingId:'feedback-binding',sourceGeneration:'1',expectedValue:true,timeoutMillis:5000};
test('independent feedback requires distinct source, explicit boolean and bounded deadline',()=>{
 assert.deepEqual(validateTarget({...t,feedback:f}),[]);
 for(const feedback of [null,{...f,pointId:'p'},{...f,bindingId:'b'},{...f,expectedValue:'true'},{...f,timeoutMillis:99},{...f,timeoutMillis:30001},{...f,extra:true}])assert.ok(validateTarget({...t,feedback}).length);
 assert.ok(validateTarget({...t,equipmentId:'',feedback:f}).length);
});

const protocol={schemaVersion:1,kind:'iec104Single',channelId:'c',commonAddress:1,ioa:500,close:true,selectBeforeExecute:true};
const feedbackCommand=(mode='protocol')=>({schemaVersion:1,projectId:'project',commandId:'command',idempotencyKey:'command',target:{...t,approvalRequired:false,feedback:f,executionMode:mode,...(mode==='protocol'?{protocolControl:protocol}:{})},parameter:{type:'none',value:''},actor:{actorId:'operator',authzVersion:'1'},approver:{actorId:'',authzVersion:'0'},requestSha256:'a'.repeat(64),deadline:'2026-10-23T00:00:30.000Z',createdAt:'2026-10-23T00:00:00.000Z',updatedAt:'2026-10-23T00:00:02.000Z',approvedAt:null,executionGeneration:'1',rowVersion:'3',status:'protocol_completed',reasonCode:mode==='protocol'?'CONTROL_PROTOCOL_FEEDBACK_MATCHED':'CONTROL_SIMULATION_FEEDBACK_MATCHED',archived:false,availableActions:['control.read'],feedbackEvidence:{armedAt:'2026-10-23T00:00:00.000Z',protocolCompletedAt:'2026-10-23T00:00:01.000Z',deadline:'2026-10-23T00:00:05.000Z',streamId:'stream',baselineSeconds:'1792713600',baselineNanos:0,sample:{sequence:'9007199254740993',value:true,receivedSeconds:'1792713601',receivedNanos:500000000,sourceTime:{seconds:'1792713601',nanos:500000000,precision:3,trusted:true},quality:{validity:'good',freshness:'fresh',test:false,substituted:false}}}});
test('feedback results require matching execution mode, completion and a complete independent sample',()=>{
 for(const mode of ['simulation','protocol']){
  const command=feedbackCommand(mode);assert.equal(validateCommand(command,'project','command'),true);
  for(const mutate of [value=>value.reasonCode=mode==='protocol'?'CONTROL_SIMULATION_FEEDBACK_MATCHED':'CONTROL_PROTOCOL_FEEDBACK_MATCHED',value=>delete value.feedbackEvidence,value=>delete value.target.feedback,value=>value.status='sent',value=>value.status='feedback_verified',value=>value.reasonCode='',value=>value.feedbackEvidence.protocolCompletedAt='',value=>value.feedbackEvidence.sample={value:true},value=>value.feedbackEvidence.sample.value=false,value=>value.feedbackEvidence.sample.receivedSeconds=1792713601,value=>value.feedbackEvidence.sample.quality.test=true,value=>value.feedbackEvidence.sample.quality.freshness='stale',value=>value.feedbackEvidence.sample.sourceTime.precision=5,value=>value.feedbackEvidence.sample.quality.raw={protocol:'iec104',bits:1},value=>value.feedbackEvidence.sample.extra=true]){
   const invalid=structuredClone(command);mutate(invalid);assert.equal(validateCommand(invalid,'project','command'),false);
  }
  const withRaw=structuredClone(command);withRaw.feedbackEvidence.sample.sourceTime=null;withRaw.feedbackEvidence.sample.quality.raw={protocol:'iec104',bits:'0'};assert.equal(validateCommand(withRaw,'project','command'),true);
 }
});
test('pending feedback keeps sent state and cannot contain a completed sample',()=>{
 const pending=feedbackCommand();pending.status='sent';pending.reasonCode='CONTROL_FEEDBACK_PENDING';pending.feedbackEvidence.sample={};
 assert.equal(validateCommand(pending,'project','command'),true);
 for(const mutate of [value=>value.feedbackEvidence.protocolCompletedAt='',value=>value.status='ready',value=>value.feedbackEvidence.sample={value:true}]){
  const invalid=structuredClone(pending);mutate(invalid);assert.equal(validateCommand(invalid,'project','command'),false);
 }
 const legacy=feedbackCommand();delete legacy.feedbackEvidence;delete legacy.target.feedback;legacy.status='feedback_verified';legacy.reasonCode='';assert.equal(validateCommand(legacy,'project','command'),true);
});
test('only envelope 3 enables manual protocol feedback while legacy reads retain their execution boundaries',()=>{
 const runtime={current:true,availableActions:['control.request'],configRevision:'r',sourceGeneration:'1'};
 const page={enabled:true,simulationOnly:false,schemaVersion:3,targetSet:{revisionId:'r'}};
 const target={...t,executionMode:'protocol',protocolControl:protocol,feedback:f};
 assert.equal(canRequestControl(page,target,runtime),true);
 for(const version of [1,2,4])assert.equal(canRequestControl({...page,schemaVersion:version},target,runtime),false);
 for(const version of [2,3]){const withoutFeedback={...target};delete withoutFeedback.feedback;assert.equal(canRequestControl({...page,schemaVersion:version},withoutFeedback,runtime),true);}
 assert.equal(canRequestControl({...page,schemaVersion:1,simulationOnly:true},t,runtime),true);
 assert.equal(canRequestControl({...page,simulationOnly:true},target,runtime),false);
 assert.equal(canRequestControl({...page,enabled:false},target,runtime),false);
 assert.equal(canRequestControl(page,{...target,enabled:false},runtime),false);
 assert.equal(canRequestControl(page,target,{...runtime,availableActions:['control.read']}),false);
 assert.equal(canRequestControl(page,target,{...runtime,current:false}),false);
 assert.equal(canRequestControl(page,target,{...runtime,configRevision:'old'}),false);
 assert.equal(canRequestControl(page,target,runtime,true),false);
});
test('protocol approval uses the same capability boundary while cancellation remains independently available',()=>{
 const command=feedbackCommand();command.status='awaiting_approval';command.availableActions=['control.approve','control.cancel'];
 for(const [version,simulationOnly,expectedApproval] of [[1,true,false],[2,false,false],[3,false,true]]){
  const page={enabled:true,schemaVersion:version,simulationOnly};
  assert.deepEqual(commandActions(command,'another-operator',page.enabled&&supportsControlMode(page,command.target)),{approve:expectedApproval,cancel:true});
 }
});
test('protocol feedback labels distinguish waiting and matching without claiming physical causation',()=>{
 const protocol=feedbackCommand(),simulation=feedbackCommand('simulation');
 assert.match(resultLabel(protocol),/协议回执与独立反馈条件已匹配/);assert.match(resultLabel(protocol),/不证明命令与设备动作的因果/);
 assert.match(resultLabel(simulation),/模拟独立反馈条件已匹配/);assert.match(resultLabel(simulation),/不证明现场设备动作/);
 assert.equal(commandStatusLabel({...protocol,status:'sent',reasonCode:'CONTROL_FEEDBACK_PENDING'}),'协议回执已完成 · 待独立反馈');
 assert.equal(commandStatusLabel(protocol),'协议已完成 · 独立反馈匹配');assert.equal(commandStatusLabel(simulation),'模拟已完成 · 独立反馈匹配');
 assert.match(feedbackPolicyLabel(protocol.target),/feedback = true，5000 毫秒/);
 assert.match(feedbackResultNotice(protocol.target),/协议回执完成后仍须等待独立实时反馈/);
 assert.match(feedbackResultNotice(simulation.target),/模拟执行后等待独立实时反馈/);
 assert.equal(resultLabel({...protocol,status:'result_unknown',reasonCode:'CONTROL_FEEDBACK_TIMEOUT'}),'反馈超时，结果未知');
 assert.doesNotMatch([resultLabel(protocol),resultLabel(simulation),feedbackResultNotice(protocol.target)].join(''),/feedback_verified|反馈已核验|物理因果已验证|设备动作已确认/);
});
