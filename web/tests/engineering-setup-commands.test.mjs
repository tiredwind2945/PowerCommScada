import test from 'node:test';
import assert from 'node:assert/strict';
import {createSetupClient} from '../features/project/setup-client.mjs';
import {createConfigurationWorkflow} from '../features/project/configuration-lifecycle.mjs';
import {createEngineeringSetupCommands} from '../features/project/engineering-setup-commands.mjs';

const json=(body,status=200)=>new Response(JSON.stringify(body),{status,headers:{'Content-Type':'application/json'}});
function fixture(){
 const values=new Map(),storage={getItem:key=>values.get(key)??null,setItem:(key,value)=>values.set(key,value),removeItem:key=>values.delete(key)};
 const journalOptions={storage,locks:{request:async(_key,_options,fn)=>fn({})}};
 let version=1,available=true,readable=true,lost=false,ready=true,lastReceipt;
 const writes=[],reads=[];
 const state=()=>({schemaVersion:'1',projectId:'p',revisionId:'r',revisionRowVersion:String(version),setupRowVersion:String(version),nodeIds:['n'],projectName:'本站',setup:{scheme:'auxiliary'},generationInputCurrent:lastReceipt?.action==='generate'});
 const fetchImpl=async(url,options={})=>{
  const path=new URL(url,'http://isolated').pathname;
  if(options.method==='POST'){
   const body=JSON.parse(options.body);
   if(path.endsWith('/plan'))return json({...state(),ready,issues:[],issueCount:0,files:[],candidates:[],channels:[],planSha256:'a'.repeat(64),planToken:'b'.repeat(64)});
   writes.push({path,body});version++;
   lastReceipt={...state(),action:path.endsWith('/setup')?'save':path.split('/').at(-1),operationId:body.operationId};
   if(lost){available=false;return json({message:'lost response'},503);}
   return json(lastReceipt);
  }
  reads.push(path);
  if(path.endsWith('/operation'))return available?json(lastReceipt):json({message:'receipt unavailable'},403);
  return readable?json(state()):json({message:'draft unavailable'},403);
 };
 let next=0;
 const client=actorUserId=>createSetupClient({projectId:'p',actorUserId,csrfToken:'c',fetchImpl,journalOptions,makeId:()=>`op-${++next}`});
 return {client,state,writes,reads,values,online:()=>{available=true;lost=false;},lose:()=>{lost=true;},readable:value=>{readable=value;},ready:value=>{ready=value;}};
}

test('shared draft commands preserve CAS and read back each confirmed write',async()=>{
 const f=fixture(),commands=createEngineeringSetupCommands({client:f.client('operator')});
 const initialized=await commands.initialize({revisionId:'r',expectedProjectRowVersion:'4',name:'本站',scheme:'auxiliary'});
 const saved=await commands.save(initialized.state,{sources:[]});
 assert.equal(f.writes[1].body.expectedRevisionRowVersion,initialized.state.revisionRowVersion);
 assert.equal(f.writes[1].body.expectedSetupRowVersion,initialized.state.setupRowVersion);
 assert.equal(saved.state.revisionRowVersion,saved.receipt.revisionRowVersion);
 assert.deepEqual(f.writes.map(item=>item.path),['/api/v1/engineering/initialize','/api/v1/engineering/setup']);
 assert.equal(f.reads.length,2);
});

test('modelling and acquisition use save/prepare without dispatching publication',async()=>{
 for(const ready of [true,false]){
  const f=fixture();f.ready(ready);const commands=createEngineeringSetupCommands({client:f.client('operator')});
  const workflow=createConfigurationWorkflow({saveDraft:async setup=>(await commands.save(f.state(),setup)).state,prepareDraft:state=>commands.prepare(state),publishDraft:()=>assert.fail('modelling must not publish')});
  const result=await workflow.run({sources:[]},{publish:false});
  assert.equal(result.prepared.ready,ready);assert.equal(result.prepared.generated,ready);assert.equal(result.publication,null);
  assert.equal(f.writes.length,ready?2:1);
  if(ready){assert.equal(f.writes[1].body.expectedRevisionRowVersion,'2');assert.equal(f.writes[1].body.planToken,'b'.repeat(64));}
 }
});

test('lost modelling save survives reload in the same user scope and resumes only after readback and acknowledgement',async()=>{
 const f=fixture(),original=f.client('operator');f.lose();
 await assert.rejects(createEngineeringSetupCommands({client:original}).save(f.state(),{}),error=>error.operationId==='op-1');
 const reloaded=f.client('operator');assert.equal(reloaded.pendingOperation().ref.operationId,'op-1');assert.equal(f.client('another-user').pendingOperation(),null);
 f.online();f.readable(false);
 await assert.rejects(createEngineeringSetupCommands({client:reloaded}).recover(),error=>error.status===403);
 assert.equal(reloaded.pendingOperation().ref.operationId,'op-1');assert.equal(f.writes.length,1);
 f.readable(true);const recovered=await createEngineeringSetupCommands({client:reloaded}).recover();
 assert.equal(recovered.receipt.operationId,'op-1');assert.equal(reloaded.pendingOperation(),null);
 await createEngineeringSetupCommands({client:reloaded}).save(recovered.state,{});assert.equal(f.writes.length,2);
 assert.deepEqual([...f.values.keys()],[]);
});

test('unconfirmed or stale recovery never clears the original operation',async()=>{
 for(const failure of ['missing','old-readback','context']){
  let acknowledged=false,current=true;
  const commands=createEngineeringSetupCommands({isCurrent:()=>current,client:{
   recoverOperation:async options=>{assert.equal(options.retain,true);if(failure==='missing')throw Object.assign(Error('missing'),{status:404});return {revisionId:'r',revisionRowVersion:'3',setupRowVersion:'3'};},
   read:async()=>{if(failure==='context')current=false;return {revisionId:'r',revisionRowVersion:failure==='old-readback'?'2':'3',setupRowVersion:'3'};},
   acknowledgeOperation:async()=>{acknowledged=true;},
  }});
  await assert.rejects(commands.recover());assert.equal(acknowledged,false);
 }
});

test('switching identity after a write stops readback and every later generation step',async()=>{
 let current=true,reads=0,plans=0;
 const commands=createEngineeringSetupCommands({isCurrent:()=>current,client:{save:async()=>{current=false;return {revisionId:'r'};},read:async()=>{reads++;},plan:async()=>{plans++;}}});
 const workflow=createConfigurationWorkflow({isCurrent:()=>current,saveDraft:async()=>(await commands.save({revisionId:'r',revisionRowVersion:'1',setupRowVersion:'1'},{})).state,prepareDraft:state=>commands.prepare(state)});
 await assert.rejects(workflow.run(undefined,{publish:false}),error=>error.stale);assert.equal(reads,0);assert.equal(plans,0);
});
