import test from 'node:test';
import assert from 'node:assert/strict';
import {publicationBatchIntent,validPublicationBatchIntent,readPublicationBatchPending,savePublicationBatchPending,clearPublicationBatchPending} from '../features/publication/pending.mjs';
import {createPublicationBatchClient} from '../features/publication/client.mjs';
const context={actorUserId:'publisher',projectId:'project',csrfToken:'current-csrf'};
const source={revisionId:'draft',projectRowVersion:'2',revisionRowVersion:'7',nodes:[{nodeId:'one',artifactRowVersion:'3'},{nodeId:'two',artifactRowVersion:'4'}]};
const memory=()=>{const map=new Map();return {getItem:key=>map.get(key)||null,setItem:(key,value)=>map.set(key,value),removeItem:key=>map.delete(key),map};};
const intent=()=>publicationBatchIntent(context,'create',{source,batchId:'batch',operationId:'original'});
test('refresh restores only the frozen original request and never invokes a network operation',()=>{
 const storage=memory(),original=intent();assert.equal(savePublicationBatchPending(context,original,storage),true);const restored=readPublicationBatchPending(context,storage);assert.deepEqual(restored,original);
 assert.equal(restored.request.expectedRevisionRowVersion,'7');assert.equal(restored.request.operationId,'original');assert.equal(readPublicationBatchPending({...context,actorUserId:'another'},storage),null);assert.equal(readPublicationBatchPending({...context,projectId:'another'},storage),null);
 clearPublicationBatchPending(context,'wrong',storage);assert.deepEqual(readPublicationBatchPending(context,storage),original);clearPublicationBatchPending(context,'original',storage);assert.equal(readPublicationBatchPending(context,storage),null);
});
test('an unresolved original cannot be silently replaced by another mutation or changed payload',()=>{
 const storage=memory(),original=intent();assert.equal(savePublicationBatchPending(context,original,storage),true);
 for(const changed of [{...original,action:'dispatch'},{...original,request:{...original.request,operationId:'new'}},{...original,request:{...original.request,expectedProjectRowVersion:'3'}}])assert.equal(savePublicationBatchPending(context,changed,storage),false);
 const denied={getItem:()=>null,setItem:()=>{throw Error('denied');}};assert.equal(savePublicationBatchPending(context,original,denied),false);
});
test('unknown versions, invalid source sets, foreign scopes and precision-losing CAS are rejected',()=>{
 const original=intent();for(const change of [r=>r.schemaVersion=2,r=>r.actorUserId='other',r=>r.request.batchId+='\n',r=>r.request.expectedRevisionRowVersion='7\n',r=>r.request.expectedRevisionRowVersion=7,r=>r.request.expectedRevisionRowVersion='18446744073709551615',r=>r.request.nodes.reverse(),r=>r.request.nodes.push(r.request.nodes[0]),r=>r.request.approved=true]){const changed=structuredClone(original);change(changed);assert.equal(validPublicationBatchIntent(changed,context),false);}
});
test('an explicit retry uses the same action, original ID and CAS with current CSRF',async()=>{
 for(const action of ['create','dispatch','reconcile','retry-known-old']){
  const original=action==='create'?intent():publicationBatchIntent(context,action,{batch:{batchId:'batch',rowVersion:'9'},operationId:'original',nodeId:'one'});let calls=0,sent;
  const client=createPublicationBatchClient(context,async(url,options)=>{++calls;sent={url,options};throw new Error('response lost');});
  await assert.rejects(client.submitIntent(JSON.parse(JSON.stringify(original))));assert.equal(calls,1);assert.deepEqual(JSON.parse(sent.options.body),original.request);assert.equal(sent.options.headers['X-CSRF-Token'],'current-csrf');assert.equal(sent.url,'/api/v1/publication-batches'+(action==='create'?'':'/'+action));
  await assert.rejects(createPublicationBatchClient({...context,actorUserId:'other'},async()=>{throw Error('must not send');}).submitIntent(original),/不匹配/);
 }
});
