import test from 'node:test';
import assert from 'node:assert/strict';
import {createPublicationRecovery, createPublicationState, publicationRestoreDenied, publicationEditingLocked, resolvePublicationReviewFailure} from '../features/project/publication-recovery.mjs';
import {publicationCacheKey, readPublicationCache} from '../features/project/publication-cache.mjs';

const task = {projectId:'project',publicationId:'original',revisionId:'draft',nodeId:'node',status:'pending_authorization'};

test('manual dispatch with a lost reply keeps the exact task locked for both entry points', async t => {
  const prefix = 'powercomm:';
  const keys = [];
  const data = new Map();
  const storage = {getItem:key => data.get(key) ?? null, setItem:(key, value) => data.set(key, value),
    removeItem:key => data.delete(key)};
  const properties = Object.getOwnPropertyDescriptors(globalThis);
  Object.defineProperties(globalThis, {
    localStorage:{value:storage, configurable:true},
    sessionStorage:{value:null, configurable:true},
    navigator:{value:{locks:{request:async (key, _options, callback) => {
      keys.push(key);
      return callback({name:key});
    }}}, configurable:true},
  });
  t.after(() => {
    for (const name of ['localStorage','sessionStorage','navigator']) {
      if (properties[name]) Object.defineProperty(globalThis, name, properties[name]);
      else delete globalThis[name];
    }
  });
  const actor = 'operator';
  const first = createPublicationState();
  const reads = [];
  let dispatches = 0;
  const client = {
    dispatchTask:async candidate => {
      assert.equal(candidate, task);
      assert.equal(readPublicationCache(actor, task.projectId).dispatchAttempted, true);
      dispatches++;
      throw Error('下发结果未知');
    },
    dispatch:async () => assert.fail('the reviewed entry must not dispatch the original task again'),
    query:async original => {
      reads.push(original.publicationId);
      assert.equal(original.nodeId, task.nodeId);
      return task;
    },
    queryById:async () => assert.fail('known original task must be queried by its full identity'),
  };
  const mount = flow => createPublicationRecovery({
    scope:() => ({flow, actor, projectId:task.projectId, current:() => true}),
    createClient:() => client, onChange(){}, onTask(){},
    onError:() => true,
  });
  const manual = mount(first);
  await manual.submit({task, manual:true});
  assert.equal(first.phase, 'waiting');
  await manual.lookup(task.publicationId);
  assert.equal(first.phase, 'waiting');

  const reviewed = {...createPublicationState(), task, client, phase:'review'};
  await mount(reviewed).submit({task, review:{task}});
  assert.equal(reviewed.phase, 'waiting');
  assert.equal(dispatches, 1);
  assert.deepEqual(reads, [task.publicationId, task.publicationId]);
  assert.deepEqual(keys, Array(2).fill(prefix + publicationCacheKey(actor, task.projectId)));
});
test('the existing task discovered on conflict is polled after the lookup releases its guard', async () => {
  const flow = {...createPublicationState(), relatedPublicationId:task.publicationId};
  const calls = [];
  const completed = {...task, status:'completed'};
  flow.client = {
    queryById:async id => {calls.push(id); return {...task, status:'activating'};},
    query:async original => {calls.push(original.publicationId); return completed;},
  };
  let finish;
  const settled = new Promise(resolve => {finish=resolve;});
  const recovery = createPublicationRecovery({scope:()=>({flow,projectId:task.projectId,current:()=>true}), onChange(){},
    onTask:result=>{if (result === completed) finish();}});
  await recovery.related();
  await settled;
  assert.equal(flow.phase, 'completed');
  assert.deepEqual(calls, ['original','original']);
  assert.equal(flow.pollTimer, null);
});

test('a task read from a former engineering scope cannot change the current display', async () => {
  const flow = {...createPublicationState(), task, phase:'waiting'};
  let current = true, complete;
  flow.client = {query:() => new Promise(resolve => {complete=resolve;})};
  const recovery = createPublicationRecovery({scope:()=>({flow,projectId:task.projectId,current:()=>current}),
    onTask:()=>assert.fail('stale task must not reach the view')});
  const pending = recovery.poll();
  current = false;
  complete({...task,status:'completed'});
  await pending;
  assert.equal(flow.phase, 'waiting');
  assert.equal(flow.querying, false);
});
test('only a definite publication permission denial without an attempted dispatch permits draft editing',()=>{
  const denied={status:403,code:'PUBLICATION_ACCESS_DENIED'};
  assert.equal(publicationRestoreDenied(denied),true);
  assert.equal(publicationEditingLocked({phase:'idle',publishDenied:true}),false);
  assert.equal(publicationRestoreDenied(denied,{dispatchAttempted:true}),false);
  for(const error of [{status:403,code:'SCOPE_CHANGED'},{status:401},{status:500},Error('network failure')])
    assert.equal(publicationRestoreDenied(error),false);
  for(const phase of ['restoring','restore_error','preparing','review','submitting','publishing','waiting','unknown'])
    assert.equal(publicationEditingLocked({phase}),true);
});
test('configuration failures release editing only after a fresh read proves the original task is still undispatched',async()=>{
  for(const error of [{status:422},{status:409},{status:404},{configurationIssue:true},{stalePending:true}]){
    let reads=0;
    const result=await resolvePublicationReviewFailure({error,task,query:async original=>{assert.equal(original,task);reads++;return {...task,rowVersion:'2'};}});
    assert.equal(reads,1);assert.equal(result.kind,'editable');assert.equal(result.task.publicationId,'original');
    assert.equal(publicationEditingLocked({phase:'review_error'}),false);
  }
});
test('a concurrently dispatched or completed task is handed back to the normal task state machine',async()=>{
  for(const status of ['preparing','actual_unknown','completed','failed']){
    const result=await resolvePublicationReviewFailure({error:{configurationIssue:true},task,query:async()=>({...task,status})});
    assert.equal(result.kind,'task');assert.equal(result.task.status,status);
  }
});
test('an uncertain read, revoked scope, attempted dispatch or wrong task cannot release editing',async()=>{
  for(const error of [{status:503},{status:401},{status:403},{status:409,code:'SCOPE_CHANGED'},{status:422,code:'EQUIPMENT_SCOPE_CHANGED'},{configurationIssue:true,stale:true},Error('network failure')]){
    const result=await resolvePublicationReviewFailure({error,task,query:async()=>assert.fail('must not reinterpret uncertainty as configuration failure')});
    assert.equal(result.kind,'waiting');
  }
  assert.equal((await resolvePublicationReviewFailure({error:{configurationIssue:true},task,dispatchAttempted:true,query:async()=>assert.fail('dispatch already attempted')})).kind,'waiting');
  for(const error of [{status:403},{status:404},Error('offline')]){
    const result=await resolvePublicationReviewFailure({error:{configurationIssue:true},task,query:async()=>{throw error;}});
    assert.equal(result.kind,'waiting');assert.equal(result.error,error);
  }
  for(const field of ['projectId','publicationId','revisionId','nodeId'])
    assert.equal((await resolvePublicationReviewFailure({error:{configurationIssue:true},task,query:async()=>({...task,[field]:'other'})})).kind,'waiting');
});

test('pending alone never clears an uncertain dispatch, while explicit rejection requires its exact code',async()=>{
  const {publicationDispatchRejected,pendingPublicationState}=await import('../features/project/publication-recovery.mjs');
  for(const error of [{status:0},{status:503,code:'PUBLICATION_DISPATCH_UNAVAILABLE'},{status:409,code:'PUBLICATION_DISPATCH_BUSY'},{status:409,code:'PUBLICATION_DISPATCH_CONFLICT'},{status:409},{status:403,code:'SCOPE_CHANGED'}]){
    assert.equal(publicationDispatchRejected(error),false);
    const state=pendingPublicationState({dispatchAttempted:true,dispatchFailure:'请求结果未知',dispatchRejection:error});
    assert.equal(state.phase,'waiting');assert.equal(state.dispatchAttempted,true);assert.equal(publicationEditingLocked(state),true);
    assert.match(state.message,/待授权.*尚未查明/);
  }
  assert.equal(pendingPublicationState({dispatchAttempted:true}).phase,'publishing');
  assert.equal(pendingPublicationState({dispatchAttempted:false}).phase,'pending');
});

test('a node still recovering leaves the original task pending and explains what to check',async()=>{
  const {publicationDispatchRejected,pendingPublicationState}=await import('../features/project/publication-recovery.mjs');
  const rejection={status:409,code:'PUBLICATION_NODE_RECOVERING'};
  assert.equal(publicationDispatchRejected(rejection),true);
  const recovered=pendingPublicationState({dispatchAttempted:true,dispatchRejection:rejection});
  assert.equal(recovered.phase,'pending');
  assert.equal(recovered.dispatchAttempted,false);
  assert.equal(publicationEditingLocked(recovered),false);
  assert.match(recovered.message,/未下发.*采集通道连接及点位首值.*无需重做/);
});
