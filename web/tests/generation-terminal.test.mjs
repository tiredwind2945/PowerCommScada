import test from 'node:test';
import assert from 'node:assert/strict';
import {createGenerationTerminalCoordinator} from '../features/project/generation-terminal.mjs';

const binding={schemaVersion:'1',projectId:'project',revisionId:'draft',operationId:'op-1',requestSha256:'a'.repeat(64),recoveryEpoch:'e'.repeat(43),expectedSetupRowVersion:'1',expectedRevisionRowVersion:'2',freshnessProof:'proof'};
const request={projectId:'project',revisionId:'draft',expectedSetupRowVersion:'1',expectedRevisionRowVersion:'2'};
const state=(name,extra={})=>({...binding,state:name,...extra});
function memory() {const map=new Map();return {getItem:k=>map.get(k)??null,setItem:(k,v)=>map.set(k,v),removeItem:k=>map.delete(k)};}
function fixture(overrides={}) {
 const events=[];const storage=memory(),legacy=memory();
 const locks={request:async(_key,_opts,fn)=>fn({})};
 const api={prepare:async()=>{events.push('prepare');return binding;},register:async()=>{events.push('register');return state('registered');},execute:async body=>{assert.equal(body.operationId,'op-1');events.push('execute');return state('committed',{setupRowVersion:'2',revisionRowVersion:'3'});},query:async()=>{events.push('query');return state('registered');},seal:async()=>{events.push('seal');return state('sealed');},...overrides};
 const coordinator=createGenerationTerminalCoordinator({projectId:'project',actorUserId:'actor',api,storage,legacy,locks});
 return {events,storage,legacy,api,coordinator,locks};
}
test('persist before registration and clear only after exact committed receipt',async()=>{
 const f=fixture();const register=f.api.register;f.api.register=async b=>{assert.equal(f.coordinator.inspect().binding.operationId,'op-1');return register(b);};
 assert.equal((await f.coordinator.start(request)).state,'committed');assert.equal(f.coordinator.inspect(),null);
 assert.deepEqual(f.events,['prepare','register','execute']);
});
test('lost registration response never dispatches and explicit seal can resolve absent row',async()=>{
 const f=fixture({register:async()=>{throw Error('connection lost');}});
 await assert.rejects(f.coordinator.start(request));assert.equal(f.coordinator.inspect().binding.operationId,'op-1');
 await assert.rejects(f.coordinator.start(request));assert.deepEqual(f.events,['prepare']);
 assert.equal((await f.coordinator.recover({seal:true})).state,'sealed');assert.equal(f.coordinator.inspect(),null);assert.deepEqual(f.events,['prepare','seal']);
});
test('404, wrong binding, changed versions and epoch invalidation never clear evidence',async()=>{
 const f=fixture({execute:async()=>{throw Error('connection lost');}});await assert.rejects(f.coordinator.start(request));
 f.api.query=async()=>{throw Object.assign(Error('not found'),{status:404});};await assert.rejects(f.coordinator.recover());assert.ok(f.coordinator.inspect());
 f.api.query=async()=>state('committed',{requestSha256:'b'.repeat(64),setupRowVersion:'2',revisionRowVersion:'3'});await assert.rejects(f.coordinator.recover());assert.ok(f.coordinator.inspect());
 f.api.query=async()=>state('committed',{setupRowVersion:'2',revisionRowVersion:'4'});await assert.rejects(f.coordinator.recover());assert.ok(f.coordinator.inspect());
 f.api.query=async()=>state('epoch_invalidated');assert.equal((await f.coordinator.recover()).state,'epoch_invalidated');assert.ok(f.coordinator.inspect());
});
test('contradictory terminal fields cannot clear evidence or authorize dispatch',async()=>{
 const invalid=[
  state('registered',{setupRowVersion:'2'}),
  state('registered',{rejectionCode:'DENIED'}),
  state('sealed',{setupRowVersion:'2'}),
  state('sealed',{rejectionCode:'DENIED'}),
  state('epoch_invalidated',{revisionRowVersion:'3'}),
  state('rejected',{rejectionCode:'DENIED',revisionRowVersion:'3'}),
  state('rejected',{rejectionCode:'DENIED',setupRowVersion:0}),
  state('committed',{setupRowVersion:'2',revisionRowVersion:'3',rejectionCode:'DENIED'}),
 ];
 for(const response of invalid) {
  const f=fixture({execute:async()=>{throw Error('unknown');}});await assert.rejects(f.coordinator.start(request));
  f.api.query=async()=>response;
  await assert.rejects(f.coordinator.recover(),/终态无法核验/);
  assert.ok(f.coordinator.inspect());
 }
 const f=fixture({register:async()=>state('registered',{setupRowVersion:'2'})});
 await assert.rejects(f.coordinator.start(request),/终态无法核验/);
 assert.ok(f.coordinator.inspect());assert.deepEqual(f.events,['prepare']);
});
test('zero or absent unused terminal fields are accepted',async()=>{
 for(const response of [state('sealed',{setupRowVersion:'0',revisionRowVersion:'0',rejectionCode:''}),
  state('rejected',{setupRowVersion:'0',revisionRowVersion:'0',rejectionCode:'DENIED'}),
  state('committed',{setupRowVersion:'2',revisionRowVersion:'3',rejectionCode:''})]) {
  const f=fixture({execute:async()=>{throw Error('unknown');}});await assert.rejects(f.coordinator.start(request));
  f.api.query=async()=>response;assert.equal((await f.coordinator.recover()).state,response.state);
  assert.equal(f.coordinator.inspect(),null);
 }
});
test('an authenticated original receipt clears only the same account record',async()=>{
 const f=fixture({execute:async()=>{throw Error('unknown');}});await assert.rejects(f.coordinator.start(request));
 const other=createGenerationTerminalCoordinator({projectId:'project',actorUserId:'other',api:f.api,storage:f.storage,legacy:f.legacy,locks:f.locks});
 await assert.rejects(other.recover(),/原账号/);assert.ok(f.coordinator.inspect());
 f.api.query=async()=>state('committed',{setupRowVersion:'2',revisionRowVersion:'3'});await f.coordinator.recover();assert.equal(f.coordinator.inspect(),null);
});
test('storage and lock failure prevent all registration and execution',async()=>{
 const f=fixture();f.storage.setItem=()=>{throw Error('storage unavailable');};await assert.rejects(f.coordinator.start(request));assert.deepEqual(f.events,['prepare']);
 const blocked=createGenerationTerminalCoordinator({projectId:'project',actorUserId:'actor',api:f.api,storage:memory(),legacy:memory(),locks:{request:async(_k,_o,fn)=>fn(null)}});
 await assert.rejects(blocked.start(request));assert.deepEqual(f.events,['prepare']);
});
test('session switch after dispatch retains original record',async()=>{
 let current=true;const f=fixture();const c=createGenerationTerminalCoordinator({projectId:'project',actorUserId:'actor',api:f.api,storage:f.storage,legacy:f.legacy,locks:f.locks,isCurrent:()=>current});
 f.api.execute=async()=>{current=false;return state('committed',{setupRowVersion:'2',revisionRowVersion:'3'});};
 await assert.rejects(c.start(request));current=true;assert.ok(c.inspect());
});
test('maximum committed row version is valid when expected version is one less',async()=>{
 const f=fixture();const expected='18446744073709551614',next='18446744073709551615';
 const b={...binding,expectedSetupRowVersion:expected,expectedRevisionRowVersion:expected};
 f.api.prepare=async()=>b;f.api.register=async()=>({...b,state:'registered'});
 f.api.execute=async()=>({...b,state:'committed',setupRowVersion:next,revisionRowVersion:next});
 const result=await f.coordinator.start({...request,expectedSetupRowVersion:expected,expectedRevisionRowVersion:expected});
 assert.equal(result.setupRowVersion,next);assert.equal(f.coordinator.inspect(),null);
});
