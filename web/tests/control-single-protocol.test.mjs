import test from 'node:test';
import assert from 'node:assert/strict';
import {canRequestControl,validateCommand,validateParameterForTarget,validateTargetSet} from '../features/control/model.mjs';
import {createControlRequest} from '../features/control/submission.mjs';
import {createControlClient} from '../features/control/client.mjs';
import {feedbackPolicyLabel,executionModeLabel} from '../features/control/presentation.mjs';

const projectId='sample-project',revisionId='draft',pointId='point';
const target={targetId:'target',equipmentId:'equipment',nodeId:'engine',pointId,targetBindingId:'binding',action:'setpoint',parameterType:'decimal',
  minimum:'0',maximum:'50',approvalRequired:true,configRevision:revisionId,sourceGeneration:'3',enabled:true,executionMode:'protocol',
  operation:{name:'设置模拟量',unit:'kV',step:'0.1',choices:[],maximumAgeMillis:0},
  protocolControl:{schemaVersion:2,kind:'iec104Typed',channelId:'channel',commonAddress:1,ioa:71,selectBeforeExecute:false,
    typeId:50,valueSource:'parameter',value:'',scale:'1',offset:'0'},
  feedback:{pointId:'feedback',bindingId:'feedback-binding',sourceGeneration:'3',timeoutMillis:1000,
    predicate:{kind:'range',value:'',minimum:'0.2',maximum:'0.1'},expectedSource:'parameter'}};
const runtime={targetId:'target',current:true,reasonCode:'',availableActions:['control.read','control.request'],
  configRevision:revisionId,sourceGeneration:'3',executionGeneration:'2'};
const targetSet={schemaVersion:2,projectId,revisionId,rowVersion:'3',revisionRowVersion:'3',targets:[target],scenes:[]};
const caps={protocolScenes:false,automaticProtocolScenes:false,investigation:false,release:false,typedProtocol:true,managedDirect:true};
const page={schemaVersion:4,enabled:true,simulationOnly:false,capabilities:caps,targetSet,runtime:[runtime]};
const parameter={type:'decimal',value:'10.3'};
test('advanced single request needs both actual ready state, matching capability flags and explicit scoped permission',()=>{
  assert.equal(canRequestControl(page,target,runtime),true);
  for(const rv of [{current:false},{reasonCode:'UNSAFE'},{configRevision:'obsolete'},{sourceGeneration:'4'},{availableActions:['control.read']},{availableActions:['control.request']}])
    assert.equal(canRequestControl(page,target,{...runtime,...rv}),false);
  for(const cv of [{managedDirect:false},{typedProtocol:false}])
    assert.equal(canRequestControl({...page,capabilities:{...caps,...cv}},target,runtime),false);
  assert.equal(canRequestControl(page,target,runtime,true),false);
  assert.equal(canRequestControl(page,{...target,approvalRequired:false},runtime),false);
  assert.equal(canRequestControl(page,{...target,protocolControl:{...target.protocolControl,typeId:49}},runtime),false);
  assert.equal(canRequestControl({...page,capabilities:{...caps,managedDirect:false}},
    {...target,protocolControl:{...target.protocolControl,selectBeforeExecute:true}},runtime),true);
  const {operation,...legacy}=target;
  const discrete={...legacy,action:'close',parameterType:'none',minimum:'',maximum:'',
    protocolControl:{schemaVersion:1,kind:'iec104Single',channelId:'channel',commonAddress:1,ioa:71,close:true,selectBeforeExecute:false},
    feedback:{pointId:'feedback',bindingId:'feedback-binding',sourceGeneration:'3',timeoutMillis:1000,expectedValue:true}};
  assert.equal(canRequestControl({...page,capabilities:{...caps,typedProtocol:false}},discrete,runtime),true);
});
test('fixed engineering unit is copied from the published target and decimal step is exact',()=>{
  assert.equal(validateParameterForTarget(parameter,target),'');
  assert.match(validateParameterForTarget({type:'decimal',value:'10.30001'},target),/步长/);
  assert.match(validateParameterForTarget({type:'decimal',value:'50.01'},target),/范围/);
  assert.equal(createControlRequest(projectId,page,target,runtime,parameter).engineeringUnit,'kV');
  assert.match(executionModeLabel(target),/直控/);
  assert.match(feedbackPolicyLabel(target),/下偏差 0.2 \/ 上偏差 0.1 kV/);
  assert.equal(validateTargetSet(targetSet,projectId,revisionId),false,'legacy draft must remain closed to typed targets');
  assert.equal(validateTargetSet(targetSet,projectId,revisionId,true),true);
});
const command={schemaVersion:2,projectId,commandId:'origin',idempotencyKey:'origin',target,parameter,
  actor:{actorId:'requester',authzVersion:'1'},approver:{actorId:'reviewer',authzVersion:'1'},
  requestSha256:'0'.repeat(64),deadline:'2030-01-01T00:00:30.000Z',createdAt:'2030-01-01T00:00:00.000Z',
  updatedAt:'2030-01-01T00:00:01.100Z',approvedAt:'2030-01-01T00:00:01.000Z',executionGeneration:'2',rowVersion:'2',
  status:'protocol_completed',reasonCode:'CONTROL_PROTOCOL_FEEDBACK_MATCHED',archived:false,availableActions:['control.read'],
  wireValue:{typeId:50,engineeringValue:'10.3',protocolValue:'10.3',encodedHex:'cdcc2441'},
  feedbackEvidence:{armedAt:'2030-01-01T00:00:01.000Z',protocolCompletedAt:'2030-01-01T00:00:01.050Z',deadline:'2030-01-01T00:00:02.000Z',streamId:'stream',
    baselineSeconds:'1893456001',baselineNanos:0,sample:{sequence:'10',value:{type:'decimal',value:'103',scale:1},receivedSeconds:'1893456001',
      receivedNanos:100000000,sourceTime:null,quality:{validity:'good',freshness:'fresh',test:false,substituted:false}}}};
test('typed command readback accepts correctly matched separate feedback, rejects out of bounds and false receipt shapes',()=>{
  assert.equal(validateCommand(command,projectId),true);
  for(const observed of [{type:'decimal',value:'105',scale:1},{type:'boolean',value:true},{type:'float64',value:'7ff0000000000000'}]){
    const mutated=structuredClone(command);mutated.feedbackEvidence.sample.value=observed;
    assert.equal(validateCommand(mutated,projectId),false);
  }
  assert.equal(validateCommand({...command,wireValue:{...command.wireValue,engineeringValue:'10.4'}},projectId),false);
  assert.equal(validateCommand({...command,schemaVersion:1},projectId),false);
  assert.equal(validateCommand({...command,commandId:'different'},projectId,'origin'),false);
});
test('shared client reads typed data only from published/runtime paths and writes only the unit-bound v1 request',async()=>{
  const posted=[];
  const client=createControlClient({projectId,revisionId,csrfToken:'mock'},async(path,options)=>{
    if(path.startsWith('/api/v1/control/published-targets')||path.startsWith('/api/v1/control/targets'))return Response.json(page);
    posted.push(JSON.parse(options.body));return Response.json({schemaVersion:1,command});
  });
  assert.deepEqual((await client.published(undefined,'equipment')).targetSet,targetSet);
  await assert.rejects(client.published(undefined,'another'),err=>err.status===502);
  await assert.rejects(client.draft(),err=>err.status===502);
  const request={...createControlRequest(projectId,page,target,runtime,parameter),commandId:'origin',idempotencyKey:'origin'};
  await assert.rejects(client.create({...request,engineeringUnit:' kV '}),err=>err.status===400);
  const result=await client.create(request);
  assert.equal(result.schemaVersion,2);
  assert.equal(posted.length,1);
  assert.equal(posted[0].schemaVersion,1);
  assert.equal(posted[0].engineeringUnit,'kV');
});
