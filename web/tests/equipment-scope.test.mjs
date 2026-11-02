import {test} from 'node:test';
import assert from 'node:assert/strict';
import {createEquipmentScopeClient,saveScopePending,readScopePending,clearScopePending} from '../features/equipment/scope-client.mjs';
import {subscribeAuthorityInvalidation,invalidateAuthorityViews} from '../shared/lifecycle/authority-events.mjs';
const context={projectId:'p',revisionId:'r',actorUserId:'u',csrfToken:'csrf'};
const ok=body=>({ok:true,json:async()=>body});
const profile=(next='',revision='r')=>({schemaVersion:2,projectId:'p',revisionId:revision,scopeGraphVersion:'3',projectionOnly:true,directory:{projectId:'p',stations:[],areas:[],equipment:[]},nextCursor:next});
test('runtime projection uses paged center endpoint and preserves one graph version',async()=>{
  const urls=[];const client=createEquipmentScopeClient(context,async url=>{urls.push(url);return ok(profile(urls.length===1?'opaque':''));});
  const result=await client.runtimePublished();assert.equal(urls.length,2);assert.ok(urls[0].startsWith('/api/v2/equipment/catalog?'));assert.ok(urls[1].includes('cursor=opaque'));assert.equal(result.projectionOnly,true);
});
test('runtime projection rejects cross-project and cross-revision late pages',async()=>{
  let n=0;const client=createEquipmentScopeClient(context,async()=>ok(profile(++n===1?'next':'',n===1?'r':'other')));
  await assert.rejects(client.runtimePublished(),error=>error.status===409);
  await assert.rejects(createEquipmentScopeClient(context,async()=>ok({...profile(),projectId:'other'})).catalog(),error=>error.status===502);
});
test('assignment sends both CAS and explicit independent ownership intent',async()=>{
  let sent;const client=createEquipmentScopeClient(context,async(url,init)=>{sent={url,init,body:JSON.parse(init.body)};return ok({schemaVersion:2,projectId:'p'});});
  await client.save([{pointId:'point',ownerType:'equipment',ownerId:'device',expectedRowVersion:'2'}],'9','operation');
  assert.equal(sent.init.method,'PUT');assert.equal(sent.init.headers['X-CSRF-Token'],'csrf');assert.equal(sent.body.expectedRevisionRowVersion,'9');assert.equal(sent.body.changes[0].expectedRowVersion,'2');assert.equal(sent.body.approved,undefined);assert.equal(sent.body.trustedAncestors,undefined);
});
test('unknown write is never automatically retried',async()=>{
  let writes=0;const client=createEquipmentScopeClient(context,async()=>{writes++;throw Error('connection lost after commit');});
  await assert.rejects(client.save([{pointId:'point',ownerType:'unassigned',ownerId:'',expectedRowVersion:'0'}],'9','original'),error=>error.status===0);assert.equal(writes,1);
});
test('pending reference stores no form data and cannot silently replace unknown operation',()=>{
  const map=new Map(),storage={getItem:key=>map.get(key),setItem:(key,value)=>map.set(key,value),removeItem:key=>map.delete(key)};
  assert.equal(saveScopePending(context,{operationId:'original',kind:'assignment',password:'secret',changes:[1]},storage),true);
  assert.deepEqual(readScopePending(context,storage),{operationId:'original',kind:'assignment'});
  assert.equal(saveScopePending(context,{operationId:'different',kind:'assignment'},storage),false);clearScopePending(context,'different',storage);assert.ok(readScopePending(context,storage));clearScopePending(context,'original',storage);assert.equal(readScopePending(context,storage),null);
});
test('authority invalidation detaches listeners and carries no data',()=>{
  let calls=0;const stop=subscribeAuthorityInvalidation(()=>calls++);invalidateAuthorityViews();stop();invalidateAuthorityViews();assert.equal(calls,1);
});
