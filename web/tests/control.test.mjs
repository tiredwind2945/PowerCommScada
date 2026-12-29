import test from 'node:test';
import assert from 'node:assert/strict';
import {createControlClient} from '../features/control/client.mjs';
import {validateTarget,validateTargetSet,validateCommand,validParameter,validateParameterForTarget,commandActions,normalizeDecimal,compareDecimals,decimal} from '../features/control/model.mjs';
import {readPendingCommand,persistPendingCommand,clearPendingCommand,readPendingTargetSave,persistPendingTargetSave,clearPendingTargetSave} from '../features/control/pending.mjs';
const context={projectId:'project-1',revisionId:'revision-1',actorUserId:'actor-1',csrfToken:'csrf'};
const target={targetId:'target-1',equipmentId:'equipment-1',nodeId:'node-1',pointId:'point-1',targetBindingId:'binding-1',action:'setpoint',parameterType:'int64',minimum:'9007199254740993',maximum:'9223372036854775807',approvalRequired:true,configRevision:'revision-1',sourceGeneration:'1',enabled:true,executionMode:'simulation'};
const targetSet={schemaVersion:1,projectId:'project-1',revisionId:'revision-1',rowVersion:'9007199254740993',revisionRowVersion:'9007199254740995',targets:[target]};
const command={schemaVersion:1,projectId:'project-1',commandId:'command-1',idempotencyKey:'idem-1',target,parameter:{type:'int64',value:'9223372036854775807'},actor:{actorId:'actor-1',authzVersion:'9007199254740993'},approver:{actorId:'',authzVersion:'0'},requestSha256:'a'.repeat(64),deadline:'2026-10-13T10:00:30.000Z',createdAt:'2026-10-13T10:00:00.000Z',updatedAt:'2026-10-13T10:00:00.000Z',approvedAt:null,executionGeneration:'0',rowVersion:'1',status:'awaiting_approval',reasonCode:'',archived:false,availableActions:['control.read','control.approve','control.cancel']};
const envelope={schemaVersion:1,enabled:false,simulationOnly:true,targetSet};
const published={...envelope,runtime:[{targetId:'target-1',current:true,configRevision:'revision-1',sourceGeneration:'1',executionGeneration:'1',reasonCode:'',availableActions:['control.read']}]};
const response=(body,status=200)=>new Response(JSON.stringify(body),{status});

test('typed control parameters preserve int64 precision and reject bounds and coercion',()=>{
  assert.deepEqual(validateTarget(target),[]);assert.equal(validParameter(command.parameter),true);
  assert.equal(validateParameterForTarget({type:'int64',value:'9007199254740993'},target),'');
  assert.notEqual(validateParameterForTarget({type:'int64',value:'9007199254740992'},target),'');
  for(const value of [9223372036854775807,'9223372036854775808','-9223372036854775809','01','1e5','1\n','-0'])assert.equal(validParameter({type:'int64',value}),false);
  assert.equal(validParameter({type:'boolean',value:'false'}),true);assert.equal(validParameter({type:'boolean',value:false}),false);
  assert.equal(validParameter({type:'none',value:''}),true);assert.equal(validParameter({type:'none',value:'0'}),false);
  assert.ok(validateTarget({...target,action:'open'}).length);assert.ok(validateTarget({...target,maximum:'9007199254740992'}).length);
});

test('decimal bounds compare exact digits above 2^53, 34 decimal places and scientific notation',()=>{
  assert.equal(compareDecimals('9007199254740993','9007199254740992'),1);assert.equal(compareDecimals('9.007199254740993e15','9007199254740993'),0);
  assert.equal(compareDecimals('0.1234567890123456789012345678901234','0.1234567890123456789012345678901233'),1);
  assert.equal(compareDecimals('-0.1234567890123456789012345678901234','-0.1234567890123456789012345678901233'),-1);
  assert.equal(compareDecimals('-0.000e308','0'),0);assert.deepEqual(normalizeDecimal('1.2300e-4'),{negative:false,digits:'123',exponent:-6});
  assert.equal(decimal('999999999999999999999999999999999999e308'),true);assert.equal(compareDecimals('1e-308','0'),1);assert.equal(compareDecimals('-1e-308','0'),-1);
  for(const value of ['1e309','1e-309','NaN','Infinity','01.0','1\n','1\r\n','1.0e2\n','1'.repeat(65),1.5])assert.equal(decimal(value),false);
  const precise={...target,parameterType:'decimal',minimum:'9007199254740993.0000000000000000001',maximum:'9007199254740993.0000000000000000002'};
  assert.deepEqual(validateTarget(precise),[]);assert.equal(validateParameterForTarget({type:'decimal',value:precise.minimum},precise),'');assert.notEqual(validateParameterForTarget({type:'decimal',value:'9007199254740993.0000000000000000000'},precise),'');
  assert.ok(validateTarget({...precise,minimum:precise.maximum,maximum:precise.minimum}).length);
});

test('target sets enforce revision identity, stable target uniqueness and bounded schema',()=>{
  assert.equal(validateTargetSet(targetSet,'project-1','revision-1'),true);
  for(const bad of [{...targetSet,projectId:'other'},{...targetSet,revisionId:'other'},{...targetSet,rowVersion:1},{...targetSet,targets:[target,target]},{...targetSet,targets:[{...target,configRevision:'other'}]},{...targetSet,approved:true},{...targetSet,targets:Array.from({length:65},(_,n)=>({...target,targetId:`target-${n}`}))}])assert.equal(validateTargetSet(bad,'project-1','revision-1'),false);
});

test('HTTP command view rejects leaked session identity and forged or mismatched fields',()=>{
  assert.equal(validateCommand(command,'project-1','command-1'),true);
  for(const mutate of [value=>value.actor.sessionId='private-session',value=>value.approver.sessionId='private-session',value=>value.approved=true,value=>value.status='success',value=>value.rowVersion=2,value=>value.requestSha256='x'.repeat(64),value=>value.projectId='other',value=>value.parameter.type='decimal',value=>value.parameter.value='9007199254740992',value=>value.deadline='2026-10-13T10:00:30.000+08:00',value=>value.actor.authzVersion='0',value=>value.approver.authzVersion='1',value=>value.status='ready',value=>{value.target.approvalRequired=false;value.status='feedback_verified';value.executionGeneration='1';}]){const value=structuredClone(command);mutate(value);assert.equal(validateCommand(value,'project-1','command-1'),false);}
  assert.equal(validateCommand(command,'project-1','different'),false);
});

test('draft save sends exact operation ID, target and revision CAS without applying configuration',async()=>{
  const calls=[];const client=createControlClient(context,async(url,options)=>{calls.push({url,options});return response(url.includes('target-operations')?{schemaVersion:1,targetSet}:envelope);});
  assert.deepEqual(await client.draft(),targetSet);await client.save(targetSet,targetSet.rowVersion,targetSet.revisionRowVersion,'operation-1');
  assert.equal(calls[1].url,'/api/v1/control/targets');assert.equal(calls[1].options.method,'PUT');assert.equal(calls[1].options.headers['X-CSRF-Token'],'csrf');
  const body=JSON.parse(calls[1].options.body);assert.equal(body.operationId,'operation-1');assert.equal(body.expectedRowVersion,'9007199254740993');assert.equal(body.expectedRevisionRowVersion,'9007199254740995');assert.deepEqual(body.targetSet,targetSet);assert.equal(Object.hasOwn(body,'activeRevision'),false);
  await client.savedOperation('operation-1');assert.equal(new URL(calls[2].url,'http://localhost').pathname,'/api/v1/control/target-operations');assert.equal(new URL(calls[2].url,'http://localhost').searchParams.get('operationId'),'operation-1');
});

test('published capability and runtime observations must cover the exact authorized target set',async()=>{
  const client=createControlClient(context,async()=>response(published));assert.equal((await client.published()).enabled,false);
  for(const mutate of [body=>body.simulationOnly=false,body=>body.runtime=[],body=>body.runtime[0].targetId='other',body=>body.runtime[0].sourceGeneration=1,body=>body.runtime[0].current='true',body=>body.targetSet.targets[0].protocolAddress='danger']){const body=structuredClone(published);mutate(body);await assert.rejects(createControlClient(context,async()=>response(body)).published(),error=>error.status===502);}
});

test('a lost create acknowledgement triggers no retry; lookup preserves the original command ID',async()=>{
  const calls=[];const client=createControlClient(context,async(url,options)=>{calls.push({url,options});return options.method==='POST'?response({code:'COMMIT_UNKNOWN',message:'提交结果未知'},503):response({schemaVersion:1,commands:[command]});});
  const input={schemaVersion:1,projectId:'project-1',commandId:'command-1',idempotencyKey:'idem-1',targetId:'target-1',parameter:command.parameter,configRevision:'revision-1',sourceGeneration:'1',deadline:command.deadline};
  await assert.rejects(client.create(input),error=>error.status===503);assert.equal(calls.length,1);assert.deepEqual((await client.commands('command-1'))[0],command);
  assert.equal(calls.filter(call=>call.options.method==='POST').length,1);assert.equal(new URL(calls[1].url,'http://localhost').searchParams.get('commandId'),'command-1');assert.equal(JSON.parse(calls[0].options.body).parameter.value,'9223372036854775807');
  await assert.rejects(client.create({...input,approved:true}),error=>error.status===400);assert.equal(calls.length,2);
});

test('approval and cancellation only send original command reference and expected state version',async()=>{
  const calls=[];const client=createControlClient(context,async(url,options)=>{calls.push({url,options});return response({schemaVersion:1,command});});
  await client.action('approve','command-1','9007199254740993');assert.deepEqual(JSON.parse(calls[0].options.body),{schemaVersion:1,projectId:'project-1',commandId:'command-1',expectedRowVersion:'9007199254740993'});assert.equal(calls[0].url,'/api/v1/control/approve');
  assert.equal(commandActions(command,'actor-1',true).approve,false);assert.equal(commandActions(command,'another-actor',true).approve,true);assert.equal(commandActions(command,'another-actor',false).approve,false);
  for(const status of ['dispatching','sent','protocol_completed','result_unknown'])assert.equal(commandActions({...command,status},'another-actor',true).cancel,false);
  assert.deepEqual(commandActions({...command,archived:true},'another-actor',true),{approve:false,cancel:false});assert.deepEqual(commandActions(command,'another-actor',true,true),{approve:false,cancel:false});
});

const storage=()=>{const values=new Map();return {getItem:key=>values.get(key) ?? null,setItem:(key,value)=>values.set(key,value),removeItem:key=>values.delete(key),values};};
test('pending command restoration is actor and project scoped and never persists payloads or grants',()=>{
  const store=storage();assert.equal(persistPendingCommand(context,'command-original',store),true);assert.equal(persistPendingCommand(context,'other-command',store),false);
  assert.deepEqual(readPendingCommand(context,store),{projectId:'project-1',actorUserId:'actor-1',commandId:'command-original'});assert.equal(readPendingCommand({...context,actorUserId:'other'},store),null);assert.equal(readPendingCommand({...context,projectId:'other'},store),null);
  assert.doesNotMatch([...store.values.values()].join(''),/csrf|parameter|deadline|sessionId|approved/);clearPendingCommand(context,'other-command',store);assert.ok(readPendingCommand(context,store));clearPendingCommand(context,'command-original',store);assert.equal(readPendingCommand(context,store),null);
  const denied={getItem:()=>null,setItem:()=>{throw new Error('storage denied');}};assert.equal(persistPendingCommand(context,'command-1',denied),false);
});
test('unknown target saves remain independent of command references and cannot cross revisions',()=>{
  const store=storage();assert.equal(persistPendingTargetSave(context,'operation-original',store),true);assert.equal(persistPendingCommand(context,'command-original',store),true);assert.equal(readPendingTargetSave({...context,revisionId:'other'},store),null);assert.equal(persistPendingTargetSave(context,'replacement',store),false);
  clearPendingTargetSave(context,'operation-original',store);assert.equal(readPendingTargetSave(context,store),null);assert.ok(readPendingCommand(context,store));
});

test('protocol commands require explicit bounded addresses and preserve legacy unsupported targets',()=>{
 const p={schemaVersion:1,kind:'iec104Single',channelId:'channel-1',commonAddress:1,ioa:500,close:true,selectBeforeExecute:true};
 const t={...target,action:'open',parameterType:'none',minimum:'',maximum:'',executionMode:'protocol',protocolControl:p};
 assert.deepEqual(validateTarget(t),[]);
 for(const changes of [{ioa:1.5},{ioa:'500'},{ioa:16777216},{commonAddress:0},{commonAddress:65536},{close:1},{selectBeforeExecute:false},{schemaVersion:2},{kind:'iec104Double'},{channelId:''}])assert.ok(validateTarget({...t,protocolControl:{...p,...changes}}).length);
 assert.ok(validateTarget({...t,executionMode:'simulation'}).length);
 assert.ok(validateTarget({...t,equipmentId:''}).length);
 const legacy={...t};delete legacy.protocolControl;assert.deepEqual(validateTarget(legacy),[]);
});

test('protocol capability accepts legacy envelopes and explicit version 3 with strict booleans',async()=>{
  const previous=globalThis.fetch;
  try{for(const [version,simulationOnly,accepted] of [[1,true,true],[1,false,false],[2,false,true],[2,true,true],[2,'false',false],[3,false,true],[3,true,false],[3,'false',false],[4,false,false]]){
    globalThis.fetch=async()=>response({...published,schemaVersion:version,simulationOnly});
    const client=createControlClient({projectId:'project-1',csrfToken:'csrf'});
    if(accepted)assert.equal((await client.published()).simulationOnly,simulationOnly);else await assert.rejects(()=>client.published());
  }}finally{globalThis.fetch=previous;}
});

test('draft reads, saves and operation lookups accept version 3 without widening its shape',async()=>{
  const body={schemaVersion:3,enabled:true,simulationOnly:false,targetSet,runtime:[]};
  const client=createControlClient(context,async()=>response(body));
  assert.deepEqual(await client.draft(),targetSet);
  assert.deepEqual(await client.save(targetSet,targetSet.rowVersion,targetSet.revisionRowVersion,'operation-1'),targetSet);
  assert.deepEqual(await client.savedOperation('operation-1'),targetSet);
  for(const mutate of [value=>value.simulationOnly=true,value=>delete value.simulationOnly,value=>delete value.enabled,value=>value.enabled='true',value=>value.runtime=[{}],value=>value.protocolEnabled=true,value=>value.schemaVersion=4]){
    const invalid=structuredClone(body);mutate(invalid);
    await assert.rejects(createControlClient(context,async()=>response(invalid)).draft(),error=>error.status===502);
  }
});

test('disabled v2 imports retain their actual device scope without inventing generation or command address',async()=>{
  const item={...target,enabled:false,executionMode:'protocol',sourceGeneration:'',parameterType:'decimal',minimum:'16',maximum:'32',
    operation:{name:'遥调 2 · 温度设定',unit:'℃',step:'',choices:[],maximumAgeMillis:0}};
  const data={...targetSet,schemaVersion:2,targets:[item],nextAfter:''};
  const request=async url=>{
    assert.match(url,/^\/api\/v2\/control\/targets\?/);
    const query=new URL(url,'https://example.test').searchParams;
    assert.equal(query.get('revisionId'),context.revisionId);
    assert.equal(query.get('equipmentId'),item.equipmentId);
    return response(data);
  };
  assert.deepEqual((await createControlClient(context,request).targetPage({equipmentId:item.equipmentId})).targets,[item]);
  assert.ok(validateTarget({...item,enabled:true}).length);
  assert.ok(validateTarget({...item,pointId:''}).length);
  assert.ok(validateTarget({...target,sourceGeneration:'',enabled:false}).length);
  await assert.rejects(createControlClient(context,async()=>response(data)).targetPage({equipmentId:'unrelated'}));
  await assert.rejects(createControlClient(context,async()=>response({...data,revisionId:'other'})).targetPage());
});


test('imported mode and fan levels use v2 enum codes with the original wire values',()=>{
  const targetMode={...target,enabled:false,executionMode:'protocol',sourceGeneration:'',action:'mode',parameterType:'enum',
    minimum:'',maximum:'',operation:{name:'工作模式',unit:'',step:'',maximumAgeMillis:0,
      choices:[{code:'v0',label:'送风',wireValue:'0'},{code:'v7',label:'除湿',wireValue:'7'}]}};
  assert.deepEqual(validateTarget(targetMode),[]);
  assert.equal(validateParameterForTarget({type:'enum',value:'v7'},targetMode),'');
  assert.notEqual(validateParameterForTarget({type:'enum',value:'v1'},targetMode),'');
});
