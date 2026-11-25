import test from 'node:test';
import assert from 'node:assert/strict';
import {createConfigurationLifecycle,createConfigurationWorkflow} from '../features/project/configuration-lifecycle.mjs';
const id='5eaf792e-a562-4003-b058-7430e3a384d2', sha256='a'.repeat(64);
const saved={draftId:id,baseGeneration:'7',sha256,state:'draft',publishedGeneration:null};
const published={...saved,state:'published',publishedGeneration:'8'};
const receipt={draft:published,generation:'8',sha256,runtimeState:'running',configurationSaved:true};
function fixture(overrides={}) {
  const calls=[];
  const adapter={makeId:()=>id,recoveryDelays:[0,0],
    saveDraft:async()=>{calls.push('save');return {draft:saved};},
    publishDraft:async()=>{calls.push('publish');return receipt;},
    readDraft:async()=>{calls.push('read');return {draft:published};},
    readRuntime:async()=>{calls.push('status');return receipt;},...overrides};
  return {calls,client:createConfigurationLifecycle(adapter)};
}
test('one action persists a draft then publishes its exact identity',async()=>{
 const f=fixture();assert.deepEqual(await f.client.saveAndPublish({},'7'),receipt);assert.deepEqual(f.calls,['save','publish']);
});
test('draft save response loss queries the original draft before publishing',async()=>{
 let writes=0;const f=fixture({saveDraft:async()=>{writes++;throw Error('lost');},readDraft:async()=>({draft:saved})});
 assert.deepEqual(await f.client.saveAndPublish({},'7'),receipt);assert.equal(writes,1);assert.deepEqual(f.calls,['publish']);
});
test('publication response loss polls only original task and verifies runtime revision',async()=>{
 let writes=0,reads=0;const f=fixture({publishDraft:async()=>{writes++;throw Error('lost');},readDraft:async()=>({draft:++reads<2?{...saved,state:'publishing'}:published})});
 const result=await f.client.saveAndPublish({},'7');assert.equal(result.code,'RECOVERED');assert.equal(writes,1);assert.equal(reads,2);
});
test('pending publication never causes a second publish or assumes unchanged config means success',async()=>{
 let writes=0;const f=fixture({publishDraft:async()=>{writes++;throw Error('lost');},readDraft:async()=>({draft:saved})});
 await assert.rejects(f.client.saveAndPublish({},'7'),e=>e.unknown&&e.draftId===id);assert.equal(writes,1);assert.deepEqual(f.calls,['save']);
});
test('stale runtime generation and hash remain saved but unknown',async()=>{
 for(const wrong of [{generation:'7'},{sha256:'b'.repeat(64)}]) {
  const f=fixture({publishDraft:async()=>{throw Error('lost');},readRuntime:async()=>({...receipt,...wrong})});
  await assert.rejects(f.client.saveAndPublish({},'7'),e=>e.saved&&e.unknown);
 }
});
test('another draft identity or baseline never authorizes publication',async()=>{
 for(const wrong of [{draftId:'another'},{baseGeneration:'8'},{sha256:'invalid'}]){
  const f=fixture({saveDraft:async()=>({draft:{...saved,...wrong}}),readDraft:async()=>({draft:{...saved,...wrong}})});
  await assert.rejects(f.client.saveAndPublish({},'7'));assert.equal(f.calls.includes('publish'),false);
 }
});
test('authorization denial stops recovery immediately',async()=>{
 for(const status of [401,403]){
  let reads=0;const f=fixture({publishDraft:async()=>{throw Error('lost');},readDraft:async()=>{reads++;throw Object.assign(Error('denied'),{status});}});
  await assert.rejects(f.client.saveAndPublish({},'7'),e=>e.status===status);assert.equal(reads,1);
 }
});
test('context loss after saving cannot dispatch publication',async()=>{
 let current=true;const f=fixture({isCurrent:()=>current,saveDraft:async()=>{current=false;return {draft:saved};}});
 await assert.rejects(f.client.saveAndPublish({},'7'),e=>e.code==='CONTEXT_CHANGED');assert.deepEqual(f.calls,[]);
});
test('confirmed failure stays a failure and is not retried',async()=>{
 let writes=0;const f=fixture({publishDraft:async()=>{writes++;throw Object.assign(Error('failed'),{status:503});},readDraft:async()=>({draft:{...saved,state:'failed'}})});
 await assert.rejects(f.client.saveAndPublish({},'7'),e=>e.code==='PUBLICATION_FAILED'&&!e.unknown&&!e.saved);assert.equal(writes,1);
});
test('no-op published revision is valid and invalid jumps are rejected',async()=>{
 const noOp={...receipt,generation:'7',draft:{...published,publishedGeneration:'7'}};
 assert.deepEqual(await fixture({publishDraft:async()=>noOp}).client.saveAndPublish({},'7'),noOp);
 const bad={...published,publishedGeneration:'9'};
 await assert.rejects(fixture({publishDraft:async()=>({...receipt,draft:bad}),readDraft:async()=>({draft:bad})}).client.saveAndPublish({},'7'));
});

test('saving a local draft has no publication or runtime side effect',async()=>{
 const f=fixture();const draft=await f.client.saveDraft({},'7');
 assert.deepEqual(draft,saved);assert.deepEqual(f.calls,['save']);
 assert.deepEqual(await f.client.publishDraft(draft),receipt);assert.deepEqual(f.calls,['save','publish']);
});
test('explicit publication requires the original identity, version and digest',async()=>{
 for(const wrong of [null,{}, {...saved,draftId:'other'}, {...saved,baseGeneration:'-1'}, {...saved,sha256:'bad'}]){
  const f=fixture();await assert.rejects(f.client.publishDraft(wrong));assert.deepEqual(f.calls,[]);
 }
});
test('invalid baselines cannot save a draft',async()=>{
 for(const base of ['',7,'-1','01','9223372036854775808']){
  const f=fixture();await assert.rejects(f.client.saveDraft({},base),e=>e.code==='INVALID_DRAFT_BASELINE');assert.deepEqual(f.calls,[]);
 }
});
test('published or interrupted references can only be inspected, never dispatched',async()=>{
 for(const draft of [published,{...saved,state:'publishing'},{...saved,state:'failed'}]){
  const f=fixture();try{await f.client.publishDraft(draft);}catch{}
  assert.equal(f.calls.includes('publish'),false);assert.equal(f.calls.includes('save'),false);
 }
});
test('engineering and local adapters share save, preparation and explicit publication order',async()=>{
 for(const provider of ['local','auxiliary','central']){
  const calls=[],draft={provider,revisionId:'draft',rowVersion:'2'},generated={...draft,rowVersion:'3'};
  const workflow=createConfigurationWorkflow({saveDraft:async input=>{calls.push(['save',input]);return draft;},
   prepareDraft:async value=>{assert.equal(value,draft);calls.push(['prepare']);return {ready:true,draft:generated};},
   publishDraft:async value=>{assert.equal(value,generated);calls.push(['publish']);return {state:'pending'};}});
  const result=await workflow.run('input');assert.deepEqual(calls,[['save','input'],['prepare'],['publish']]);assert.equal(result.publication.state,'pending');
 }
});
test('saving or rejected preparation never publishes a draft',async()=>{
 for(const [publish,ready] of [[false,true],[true,false]]){
  const calls=[];const workflow=createConfigurationWorkflow({saveDraft:async()=>{calls.push('save');return saved;},
   prepareDraft:async draft=>{calls.push('prepare');return {ready,draft};},publishDraft:async()=>calls.push('publish')});
  const result=await workflow.run({}, {publish});assert.equal(result.publication,null);assert.deepEqual(calls,['save','prepare']);
 }
});
test('the shared command refuses overlapping saves and does not repeat unknown writes',async()=>{
 let release,writes=0;const gate=new Promise(resolve=>release=resolve);
 const workflow=createConfigurationWorkflow({saveDraft:async()=>{writes++;await gate;return saved;},publishDraft:async()=>{writes++;throw Error('lost');}});
 const first=workflow.run({});await assert.rejects(workflow.run({}),e=>e.code==='CONFIGURATION_BUSY');release();await assert.rejects(first,/lost/);assert.equal(writes,2);
});
test('context change or invalid prepared evidence stops before publication',async()=>{
 for(const scenario of ['context','invalid']){
  let current=true,publishes=0;const workflow=createConfigurationWorkflow({isCurrent:()=>current,saveDraft:async()=>saved,
   prepareDraft:async()=>{if(scenario==='context')current=false;return {ready:true};},publishDraft:async()=>publishes++});
  await assert.rejects(workflow.run({}));assert.equal(publishes,0);
 }
});
