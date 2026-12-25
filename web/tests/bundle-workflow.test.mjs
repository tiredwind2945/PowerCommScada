import test from 'node:test';
import assert from 'node:assert/strict';
import {createBundlePublicationWorkflow,readBundlePublication} from '../features/publication/bundle-workflow.mjs';
const c={projectId:'project',actorUserId:'user',csrfToken:'csrf'},sha='a'.repeat(64);
const response=(body,status=200)=>({ok:status<300,status,json:async()=>structuredClone(body)});
function fixture({lostArtifact=false,lostDispatch=false,disabled=false,eventHistory=false}={}){
  const records=new Map(),storage={getItem:k=>records.get(k)||null,setItem:(k,v)=>records.set(k,v),removeItem:k=>records.delete(k)};
  let artifact=0,batch=null,index=0;const calls=[];
  const fetcher=async(url,options={})=>{
    const path=url.split('?')[0],write=options.method==='POST',body=write?JSON.parse(options.body):null;calls.push({path,write,body});
    if(path==='/api/v1/draft-channels/list')return response({schemaVersion:'1',projectId:'project',revisionId:'draft',revisionRowVersion:'10',channels:[{channelId:'channel',nodeId:'node',enabled:true,protocolId:'iec104'}],nextAfterChannelId:null});
    if(path==='/api/v1/draft-artifacts'){
      if(write){if(eventHistory)return response({message:'事件历史策略尚未接通'},400);artifact++;if(lostArtifact)throw Error('lost');return response({});}
      return response({schemaVersion:'1',projectId:'project',revisionId:'draft',nodeId:'node',revisionRowVersion:'10',artifactRowVersion:String(artifact),artifactCurrent:artifact>0,artifactFormat:'bundle_v1',bundlePreparationEnabled:!disabled});
    }
    if(path==='/api/v1/publication-batches/sources')return response({schemaVersion:1,projectId:'project',revisionId:'draft',projectRowVersion:'2',revisionRowVersion:'10',nodes:[{nodeId:'node',artifactRowVersion:'1',artifactFormat:'bundle_v1',modelSha256:sha,inputCount:'100000',derived:false}]});
    if(path==='/api/v1/publication-batches'&&write){batch={schemaVersion:2,projectId:'project',revisionId:'draft',batchId:body.batchId,operationId:body.operationId,requestSha256:sha,rowVersion:'1',sourceRowVersion:'10',projectRowVersion:'2',status:'pending_authorization',runtimeReady:false,nodes:[{nodeId:'node',publicationId:'task',artifactRowVersion:'1',taskRowVersion:'1',rowVersion:'1',artifactFormat:'bundle_v1',modelSha256:sha,inputCount:'100000',derived:false,taskStatus:'pending_authorization'}]};return response(batch);}
    if(path==='/api/v1/publication-batches/dispatch'){batch.status='applying';batch.rowVersion='2';if(lostDispatch)throw Error('lost');return response(batch);}
    if(path==='/api/v1/publication-batches'&&!write)return response(batch);
    throw Error('unexpected '+path);
  };
  return {storage,calls,fetcher,makeId:p=>p+'-'+(++index)};
}
test('one click prepares a 100k bundle and dispatches the original batch',async()=>{
  const f=fixture({lostArtifact:true}),w=createBundlePublicationWorkflow(c,f);await w.publish('draft');
  assert.deepEqual(f.calls.filter(x=>x.write).map(x=>x.path),['/api/v1/draft-artifacts','/api/v1/publication-batches','/api/v1/publication-batches/dispatch']);
  assert.equal(w.journal.batch.status,'applying');assert.ok(readBundlePublication(c,f.storage));
});
test('lost dispatch and refresh retain original batch and do not repeat any write',async()=>{
  const f=fixture({lostDispatch:true}),w=createBundlePublicationWorkflow(c,f);await w.publish('draft',undefined,{autoRuntime:true});
  const old=w.journal;assert.equal(old.stage,'dispatch');assert.ok(old.intent);
  const writes=f.calls.filter(x=>x.write).length;const restored=createBundlePublicationWorkflow(c,f);await restored.check();
  assert.equal(restored.journal.batchId,old.batchId);assert.equal(restored.journal.autoRuntime,true);assert.equal(f.calls.filter(x=>x.write).length,writes);await assert.rejects(restored.publish('draft'));
});
test('disabled deployment and event history policies stop before batch creation without stripping configuration',async()=>{
  for(const options of [{disabled:true},{eventHistory:true}]){const f=fixture(options),w=createBundlePublicationWorkflow(c,f);await assert.rejects(w.publish('draft'));assert.equal(f.calls.filter(x=>x.write&&x.path.startsWith('/api/v1/publication-batches')).length,0);assert.equal(w.journal.stage,'preparing');w.finish();assert.equal(readBundlePublication(c,f.storage),null);}
});
test('unavailable local journal blocks all network writes',async()=>{
  const f=fixture();f.storage.setItem=()=>{throw Error('quota');};const w=createBundlePublicationWorkflow(c,f);await assert.rejects(w.publish('draft'));assert.equal(f.calls.length,0);
});
test('restoring an applying batch only reads without repeating dispatch',async()=>{
  const f=fixture(),w=createBundlePublicationWorkflow(c,f);await w.publish('draft');
  const writes=f.calls.filter(x=>x.write).length;
  const restored=createBundlePublicationWorkflow(c,f);await restored.check();
  assert.equal(restored.journal.batch.status,'applying');
  assert.equal(f.calls.filter(x=>x.write).length,writes);
});

const impact={projectId:'project',revisionId:'draft',revisionRowVersion:'10',projectRowVersion:'2',activeRevisionId:'live'};
function reviewedBundle(alter=()=>{}){
  const f=fixture(),fetch=f.fetcher;
  f.fetcher=async(url,options)=>{
    const path=url.split('?')[0];
    if(path==='/api/v1/draft-revisions/list')
      return response({schemaVersion:'1',projectId:'project',projectRowVersion:'2',activeRevisionId:'live',drafts:[],nextBeforeRevisionNumber:null});
    if(path==='/api/v1/draft-artifacts'&&options.method!=='POST'){
      const nodeId=new URL(url,'http://example.test').searchParams.get('nodeId');
      return response({schemaVersion:'1',projectId:'project',revisionId:'draft',nodeId,revisionRowVersion:'10',
        artifactRowVersion:'1',artifactCurrent:true,artifactFormat:'bundle_v1',bundlePreparationEnabled:true});
    }
    const body=await (await fetch(url,options)).json();
    if(body.channels)body.channels.push({...body.channels[0],nodeId:'second',channelId:'other'});
    if(body.nodes)body.nodes.push({...body.nodes[0],nodeId:'second',...(body.batchId?{publicationId:'task-2'}:{})});
    if(body.batchId)alter(body);
    return response(body);
  };
  return f;
}

test('reviewed graph revision requires the complete node set from the confirmed project baseline',async()=>{
  const f=reviewedBundle(),worker=createBundlePublicationWorkflow(c,f);
  await worker.publish('draft',undefined,{impact});
  const writes=f.calls.filter(call=>call.write);
  assert.deepEqual(writes.map(call=>call.path),['/api/v1/publication-batches','/api/v1/publication-batches/dispatch']);
  assert.equal(writes[0].body.expectedProjectRowVersion,impact.projectRowVersion);
  assert.equal(writes[0].body.expectedRevisionRowVersion,impact.revisionRowVersion);
  assert.deepEqual(writes[0].body.nodes.map(n=>n.nodeId),['node','second']);
  for(const patch of [{projectId:'other'},{revisionId:'other'},{activeRevisionId:'older'},
    {projectRowVersion:'1'},{revisionRowVersion:'11'}]){
    const stale=reviewedBundle();
    await assert.rejects(createBundlePublicationWorkflow(c,stale).publish('draft',undefined,{impact:{...impact,...patch}}));
    assert(!stale.calls.some(call=>call.write));
  }
});

test('a mismatched graph batch receipt prevents dispatch and cannot be adopted after refresh',async()=>{
  for(const alter of [b=>b.nodes.pop(),b=>b.nodes[0].artifactRowVersion='2',b=>b.revisionId='other',
    b=>b.sourceRowVersion='9',b=>b.projectRowVersion='1']){
    const f=reviewedBundle(alter),worker=createBundlePublicationWorkflow(c,f);
    await assert.rejects(worker.publish('draft',undefined,{impact}),/修订或节点工件/);
    assert.equal(worker.journal.stage,'create');
    await assert.rejects(createBundlePublicationWorkflow(c,f).dispatchPending(),/修订或节点工件/);
    assert.deepEqual(f.calls.filter(call=>call.write).map(call=>call.path),['/api/v1/publication-batches']);
  }
});
