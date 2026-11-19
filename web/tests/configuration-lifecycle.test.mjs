import test from 'node:test';
import assert from 'node:assert/strict';
import {createConfigurationLifecycle} from '../features/project/configuration-lifecycle.mjs';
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
