import test from 'node:test';
import assert from 'node:assert/strict';
import {webcrypto} from 'node:crypto';
import {createConfigurationJournal} from '../features/project/configuration-journal.mjs';
import {createLocalForwardClient} from '../features/project/local-forward-client.mjs';
import {createSetupClient} from '../features/project/setup-client.mjs';
if(!globalThis.crypto)globalThis.crypto=webcrypto;
const memory=()=>{const map=new Map();return {getItem:k=>map.get(k)??null,setItem:(k,v)=>map.set(k,v),removeItem:k=>map.delete(k)};};
const serial=()=>{let held=false;return {request:async(_key,_options,run)=>{if(held)return run(null);held=true;try{return await run({});}finally{held=false;}}};};
const cfg={schemaVersion:1,channels:[],points:[],destinations:[],mappings:[]};
const json=(value,status=200)=>new Response(JSON.stringify(value),{status,headers:{'Content-Type':'application/json'}});
const options=()=>({storage:memory(),legacy:memory(),locks:serial()});
test('journal survives reload, refuses overwrite/corruption and serializes tabs',async()=>{
 const o=options(),a=createConfigurationJournal({key:'x',scope:'s',...o});await a.lock(()=>a.begin('save',{draftId:'original'}));
 const b=createConfigurationJournal({key:'x',scope:'s',...o});assert.equal(b.read().ref.draftId,'original');await assert.rejects(b.lock(()=>b.begin('save',{draftId:'new'})),/已有待核查/);
 let finish;const pending=a.lock(()=>new Promise(resolve=>finish=resolve));await assert.rejects(b.lock(()=>{}),/另一标签/);finish();await pending;o.storage.setItem('x','broken');assert.throws(()=>a.read(),/无法读取/);
});
function localFixture({lostSave=false,lostPublish=false,unwritable=false,failPublishPreRead=false}={}){
 const o=options();if(unwritable)o.storage.setItem=()=>{throw Error('quota');};let draft,savePosts=0,publishPosts=0,online=true;
 const fetchImpl=async(url,r)=>{
  if(url.endsWith('/configuration'))return json({schemaVersion:1,ok:true,instanceId:'instance-A',generation:'0',sha256:'a'.repeat(64),configuration:cfg});
  if(url.endsWith('/draft')){savePosts++;const b=JSON.parse(r.body);draft={draftId:b.draftId,baseGeneration:'0',sha256:'b'.repeat(64),state:'draft',publishedGeneration:null};if(lostSave){online=false;throw Error('lost');}return json({schemaVersion:1,ok:true,instanceId:'instance-A',draft});}
  if(!online)throw Error('offline');
  if(url.endsWith('/drafts'))return json({schemaVersion:1,ok:true,instanceId:'instance-A',drafts:[draft]});
  if(url.includes('/draft?')){if(failPublishPreRead){failPublishPreRead=false;return json({schemaVersion:1,ok:false,code:'UNAVAILABLE'},503);}return json({schemaVersion:1,ok:true,instanceId:'instance-A',draft});}
  if(url.endsWith('/publish')){publishPosts++;if(lostPublish)throw Error('lost');draft={...draft,state:'published',publishedGeneration:'1'};return json({schemaVersion:1,ok:true,instanceId:'instance-A',generation:'1',sha256:draft.sha256,runtimeState:'running',draft});}
  throw Error('unexpected '+url);
 };
 return {create:()=>createLocalForwardClient({csrfToken:'csrf',fetchImpl,journalOptions:o,recoveryDelays:[]}),online:()=>online=true,counts:()=>[savePosts,publishPosts]};
}
test('lost save after reload queries original draft and cannot issue a replacement',async()=>{
 const f=localFixture({lostSave:true});await assert.rejects(f.create().saveDraft(cfg,'0'),e=>e.unknown);f.online();const reloaded=f.create();const pending=await reloaded.recoverPending();assert.equal(pending.length,1);await assert.rejects(reloaded.saveDraft(cfg,'0'),/已有待核查/);assert.deepEqual(f.counts(),[1,0]);
});
test('unwritable durable journal prevents POST',async()=>{const f=localFixture({unwritable:true});await assert.rejects(f.create().saveDraft(cfg,'0'),/存储不可用/);assert.deepEqual(f.counts(),[0,0]);});
test('lost publish after reload remains read-only even while original draft still says draft',async()=>{
 const f=localFixture({lostPublish:true}),first=f.create();const saved=await first.saveDraft(cfg,'0');await assert.rejects(first.publishDraft(saved));const next=f.create(),pending=await next.recoverPending();assert.equal(pending[0].dispatchUncertain,true);await assert.rejects(next.publishDraft(pending[0]),e=>e.unknown);assert.deepEqual(f.counts(),[1,1]);
});
test('engineering refresh queries original operation rather than save again',async()=>{
 const o=options();let writes=0,available=false;
 const receipt={schemaVersion:'1',projectId:'project-1',operationId:'op-fixed',revisionId:'draft-1',action:'save',setupRowVersion:'2',revisionRowVersion:'2'};
 const fetchImpl=async(url,r)=>{if(r?.method==='POST'){writes++;return json({message:'invalid response'});}if(!available)return json({message:'unavailable'},403);assert.match(url,/operationId=op-fixed/);return json(receipt);};
 const create=()=>createSetupClient({projectId:'project-1',actorUserId:'user-1',csrfToken:'c',makeId:()=> 'op-fixed',fetchImpl,journalOptions:o});
 await assert.rejects(create().save({revisionId:'draft-1'}),e=>e.operationId==='op-fixed');const reloaded=create();assert.equal(reloaded.pendingOperation().ref.operationId,'op-fixed');available=true;const recovered=await reloaded.recoverOperation({retain:true});assert.equal(recovered.revisionId,'draft-1');assert.equal(reloaded.pendingOperation().ref.operationId,'op-fixed');await reloaded.acknowledgeOperation(recovered);assert.equal(reloaded.pendingOperation(),null);assert.equal(writes,1);
});

test('platform draft creation keeps its identity across a lost response and refresh',async()=>{
 const {createEngineeringWorkflow}=await import('../features/project/workflow.mjs');const o=options();let writes=0,online=false;
 const draft={schemaVersion:'1',projectId:'project-1',revisionId:'draft-fixed',status:'draft',rowVersion:'1',revisionNumber:'1',basedOnRevisionId:null};
 const fetchImpl=async(url,r)=>{if(r.method==='POST'){writes++;throw Error('lost response');}if(!online)return json({message:'unavailable'},403);if(url.includes('/draft-revisions?')&&url.includes('revisionId='))return json(draft);return json({schemaVersion:'1',projectId:'project-1',projectRowVersion:'1',activeRevisionId:null,drafts:[{...draft,changeNote:'',updatedAtUtc:'2026-11-25T00:00:00Z'}],nextBeforeRevisionNumber:null});};
 const create=()=>createEngineeringWorkflow({projectId:'project-1',actorUserId:'user-1',csrfToken:'c',makeId:()=> 'draft-fixed',fetchImpl,journalOptions:o,readAttempts:1});
 await assert.rejects(create().createDraft({projectId:'project-1',rowVersion:'1',activeRevisionId:null,status:'pending_activation'}),e=>e.revisionId==='draft-fixed');online=true;
 assert.equal((await create().listDrafts()).drafts[0].revisionId,'draft-fixed');assert.equal(writes,1);
});
test('durable task cache migrates session hints and refuses conflicting records',async()=>{
 const {readPublicationCache,rememberPublicationCache}=await import('../features/project/publication-cache.mjs');const o=options(),key='powercomm-publication:actor:project';
 const record={publicationId:'task-1',revisionId:'draft-1',nodeId:'node-1',dispatchAttempted:true};o.legacy.setItem(key,JSON.stringify(record));assert.deepEqual(readPublicationCache('actor','project',o.storage,o.legacy),record);
 rememberPublicationCache('actor','project',record,o.storage,o.legacy);assert.equal(o.legacy.getItem(key),null);assert.equal(JSON.parse(o.storage.getItem(key)).dispatchAttempted,true);
 o.legacy.setItem(key,JSON.stringify({...record,publicationId:'different'}));assert.throws(()=>readPublicationCache('actor','project',o.storage,o.legacy),/多条待核查/);
});

test('a lost replacement save keeps both the original draft and the new identity',async()=>{
 const o=options(),drafts=new Map();let writes=0,discards=0,online=true;
 const fetchImpl=async(url,r)=>{
  if(url.endsWith('/configuration'))return json({schemaVersion:1,ok:true,instanceId:'A',generation:'0',sha256:'a'.repeat(64),configuration:cfg});
  if(url.endsWith('/draft')){const b=JSON.parse(r.body),draft={draftId:b.draftId,baseGeneration:'0',sha256:'b'.repeat(64),state:'draft',publishedGeneration:null};drafts.set(draft.draftId,draft);if(++writes===2){online=false;throw Error('lost');}return json({schemaVersion:1,ok:true,instanceId:'A',draft});}
  if(!online)throw Error('offline');
  if(url.endsWith('/drafts'))return json({schemaVersion:1,ok:true,instanceId:'A',drafts:[...drafts.values()]});
  if(url.includes('/draft?'))return json({schemaVersion:1,ok:true,instanceId:'A',draft:drafts.get(new URL(url,'http://local').searchParams.get('draftId'))});
  if(url.endsWith('/draft/discard')){const b=JSON.parse(r.body);discards++;const draft=drafts.get(b.draftId);drafts.delete(b.draftId);return json({schemaVersion:1,ok:true,instanceId:'A',draft});}
  throw Error('unexpected '+url);
 };
 const create=()=>createLocalForwardClient({csrfToken:'c',fetchImpl,journalOptions:o,recoveryDelays:[]});const client=create(),original=await client.saveDraft(cfg,'0');
 await assert.rejects(client.saveDraft(cfg,'0',{replacesDraft:original}),e=>e.unknown);assert.equal(drafts.size,2);assert.equal(discards,0);online=true;
 const next=create(),pending=await next.recoverPending();assert.equal(pending.length,2);assert.equal(pending[0].replacementPending,true);
 await next.discardDraft(original);assert.equal(drafts.size,1);assert.equal((await next.recoverPending())[0].replacementPending,false);assert.equal(writes,2);assert.equal(discards,1);
});
test('lost discard response is reconciled by reading the same ID, never deleting again',async()=>{
 const o=options();let draft,deleted=false,online=true,discards=0;
 const fetchImpl=async(url,r)=>{
  if(url.endsWith('/configuration'))return json({schemaVersion:1,ok:true,instanceId:'A',generation:'0',sha256:'a'.repeat(64),configuration:cfg});
  if(url.endsWith('/draft')){draft={draftId:JSON.parse(r.body).draftId,baseGeneration:'0',sha256:'b'.repeat(64),state:'draft',publishedGeneration:null};return json({schemaVersion:1,ok:true,instanceId:'A',draft});}
  if(url.endsWith('/draft/discard')){discards++;deleted=true;online=false;throw Error('lost');}
  if(!online)throw Error('offline');
  if(url.endsWith('/drafts'))return json({schemaVersion:1,ok:true,instanceId:'A',drafts:deleted?[]:[draft]});
  if(url.includes('/draft?'))return deleted?json({schemaVersion:1,ok:false,code:'DRAFT_NOT_FOUND'},409):json({schemaVersion:1,ok:true,instanceId:'A',draft});
  throw Error('unexpected '+url);
 };
 const create=()=>createLocalForwardClient({csrfToken:'c',fetchImpl,journalOptions:o,recoveryDelays:[]}),first=create(),saved=await first.saveDraft(cfg,'0');
 await assert.rejects(first.discardDraft(saved));online=true;assert.deepEqual(await create().recoverPending(),[]);assert.equal(discards,1);
});

test('a failed pre-publication read does not mark a request as dispatched',async()=>{
 const f=localFixture({failPublishPreRead:true}),client=f.create(),draft=await client.saveDraft(cfg,'0');await assert.rejects(client.publishDraft(draft));assert.deepEqual(f.counts(),[1,0]);const next=f.create(),pending=await next.recoverPending();assert.equal(pending[0].dispatchUncertain,false);await next.publishDraft(pending[0]);assert.deepEqual(f.counts(),[1,1]);
});

test('a completed old task can be retired after another client publishes a newer configuration',async()=>{
 const o=options();let draft,generation='0';
 const fetchImpl=async(url,r)=>{
  if(url.endsWith('/configuration'))return json({schemaVersion:1,ok:true,instanceId:'A',generation,sha256:'a'.repeat(64),configuration:cfg});
  if(url.endsWith('/draft')){draft={draftId:JSON.parse(r.body).draftId,baseGeneration:'0',sha256:'b'.repeat(64),state:'draft',publishedGeneration:null};return json({schemaVersion:1,ok:true,instanceId:'A',draft});}
  if(url.endsWith('/drafts'))return json({schemaVersion:1,ok:true,instanceId:'A',drafts:[draft]});
  if(url.includes('/draft?'))return json({schemaVersion:1,ok:true,instanceId:'A',draft});
  throw Error('must not dispatch old task: '+url);
 };
 const create=()=>createLocalForwardClient({csrfToken:'c',fetchImpl,journalOptions:o,recoveryDelays:[]});await create().saveDraft(cfg,'0');draft={...draft,state:'published',publishedGeneration:'1'};generation='2';assert.deepEqual(await create().recoverPending(),[]);assert.deepEqual(await create().recoverPending(),[]);
});
