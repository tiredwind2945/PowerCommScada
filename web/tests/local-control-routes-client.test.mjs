import test from 'node:test';
import assert from 'node:assert/strict';
import {checkedControlRoutePackage,checkedControlRouteSnapshot,controlRouteDraftIssue,
  applyChannelMode,inheritChannelMode,sameChannelModes,createLocalControlRouteClient,makeControlRoute,sameControlRoutes} from '../features/forwarding/local-control-routes-client.mjs';

const target={targetId:'out-1',equipmentId:'device-a',pointId:'local-point',action:'open',revision:'cut-3',sourceGeneration:'7',unit:''};
const input={ca:'1',ioa:'17',peer:'master-a',point:'master-point-a',enabled:false};
const route=makeControlRoute(input,target);
const permission={edit:true,publish:true,export:true,import:true,rollback:true};
const snapshot={schemaVersion:1,available:true,active:false,generation:'2',draftSha256:'',published:[route],draft:null,targets:[target],
  project:'local-project',targetRevision:'cut-3',permissions:permission};

test('builds configuration from a published target and preserves protocol address limits',()=>{
  assert.deepEqual(route,{ca:1,ioa:17,peer:'master-a',point:'master-point-a',target:'out-1',action:'open',enabled:false,
    project:'local-project',revision:'cut-3',sourceGeneration:'7',unit:''});
  for(const patch of [{ca:0},{ioa:'16777216'},{peer:'../foo'},{ioa:7.5},{ioa:'1e2'}])
    assert.throws(()=>makeControlRoute({...input,...patch},target));
  assert.throws(()=>makeControlRoute(input,{...target,action:'setpoint',unit:''}));
  assert.equal(makeControlRoute(input,{...target,action:'setpoint',unit:'kV'}).unit,'kV');
});
test('distinguishes saved empty draft, unpublished state, and explicit absence of runtime authority',()=>{
  assert.equal(checkedControlRouteSnapshot(snapshot).draft,null);
  assert.deepEqual(checkedControlRouteSnapshot({...snapshot,draft:[],draftSha256:'a'.repeat(64)}).draft,[]);
  assert.throws(()=>checkedControlRouteSnapshot({...snapshot,draft:[]}));
  assert.throws(()=>checkedControlRouteSnapshot({...snapshot,active:true}));
  assert.throws(()=>checkedControlRouteSnapshot({...snapshot,generation:'9223372036854775808'}));
  assert.throws(()=>checkedControlRouteSnapshot({...snapshot,available:false}));
  assert.doesNotThrow(()=>checkedControlRouteSnapshot({...snapshot,available:false,published:[],targets:[],targetRevision:''}));
  assert.equal(sameControlRoutes([route],[Object.fromEntries(Object.entries(route).reverse())]),true);
  assert.equal(sameControlRoutes([route],[{...route,enabled:true}]),false);
});
test('permits paired open and close for the same binding, rejects collisions and stale targets',()=>{
  const close={...target,targetId:'out-2',action:'close'};
  const closing=makeControlRoute(input,close);
  assert.equal(controlRouteDraftIssue([route,closing],[target,close]),'');
  assert.match(controlRouteDraftIssue([route,{...closing,point:'other'}],[target,close]),/冲突/);
  assert.match(controlRouteDraftIssue([route,route],[target]),/冲突/);
  assert.match(controlRouteDraftIssue([route],[{...target,sourceGeneration:'8'}]),/目标版本/);
});
test('writes dispatch only separate versioned draft and release operations through same-origin CSRF',async()=>{
  const calls=[];
  const packageValue={schemaVersion:1,project:'local-project',generation:'1',sha256:'b'.repeat(64),routes:[route]};
  const client=createLocalControlRouteClient({csrfToken:'fixture',fetchImpl:async (url,opts)=>{
    calls.push([url,opts]);return Response.json(url.endsWith('/backup')?packageValue:snapshot);
  }});
  await client.read();
  await client.saveDraft(snapshot,[route]);
  await client.publish({...snapshot,draftSha256:'a'.repeat(64)});
  await client.rollback(snapshot);
  await client.importDraft(snapshot,packageValue);
  assert.deepEqual(await client.exportPublished(),packageValue);
  assert.deepEqual(calls.map(([url])=>url),['','/draft','/publish','/rollback','/import','/backup'].map(p=>'/api/forward-local/v1/control-routes'+p));
  assert.ok(calls.every(([,opts])=>opts.credentials==='same-origin'&&opts.cache==='no-store'));
  for(const [,opts] of calls.slice(1,-1)){
    const parsed=JSON.parse(opts.body);
    assert.equal(parsed.expectedGeneration,'2');
    assert.equal(parsed.schemaVersion,1);
    assert.equal(opts.headers['X-CSRF-Token'],'fixture');
  }
  assert.equal(calls[0][1].headers['X-CSRF-Token'],undefined);
  assert.deepEqual(JSON.parse(calls[2][1].body),{schemaVersion:1,expectedGeneration:'2',draftSha256:'a'.repeat(64),activationPolicy:'local104OnActivation'});
  assert.equal(JSON.parse(calls[4][1].body).package.sha256,'b'.repeat(64));
  assert.throws(()=>checkedControlRoutePackage({...packageValue,commands:[]}));
});
test('fails closed on missing CSRF, HTTP conflicts and uncertain commits without retrying',async()=>{
  let calls=0;
  const client=async (status)=>createLocalControlRouteClient({csrfToken:'ok',fetchImpl:async()=>{
    calls++; if(status===0)throw Error('network');
    return Response.json({detail:'失去连接'},{status});
  }});
  await assert.rejects(createLocalControlRouteClient({fetchImpl:async()=>{calls++;}}).publish(snapshot),/会话保护信息缺失/);
  await assert.rejects((await client(409)).publish(snapshot),e=>e.status===409&&!e.unknown);
  await assert.rejects((await client(503)).saveDraft(snapshot,[route]),e=>e.status===503&&e.unknown);
  await assert.rejects((await client(403)).publish(snapshot),e=>e.status===403&&e.unknown);
  await assert.rejects((await client(0)).publish(snapshot),e=>e.unknown);
  await assert.rejects((await client(404)).read(),/尚未提供该功能/);
  assert.equal(calls,5);
});

test('round-trips explicit direct mode without changing legacy route defaults',()=>{
  const direct={...route,upstreamMode:'direct'};
  assert.deepEqual(checkedControlRouteSnapshot({...snapshot,published:[direct]}).published,[direct]);
  assert.equal(makeControlRoute(direct,target).upstreamMode,'direct');
  assert.equal(sameControlRoutes([route],[direct]),false);
  assert.throws(()=>makeControlRoute({...direct,upstreamMode:'select'},target));
  const close={...target,targetId:'out-2',action:'close'};
  assert.match(controlRouteDraftIssue([direct,makeControlRoute(input,close)],[target,close]),/冲突/);
});

test('channel mode applies across control and setpoint without changing other scopes',()=>{
  const rows=[route,{...route,action:'setpoint'},{...route,ca:2}];
  const configured=applyChannelMode(rows,1,'direct');
  assert.deepEqual(configured.map(row=>row.upstreamMode),['direct','direct',undefined]);
  assert.deepEqual(applyChannelMode(configured,1,'selectBeforeExecute'),rows);
  assert.deepEqual(inheritChannelMode(route,{'1':'direct'}),configured[0]);
  assert.ok(sameChannelModes({'1':'direct'},{'1':'direct'}));
  assert.throws(()=>checkedControlRouteSnapshot({...snapshot,publishedModes:{'1':'mixed'}}));
});

test('accepts the full project mapping tier and rejects one past it',()=>{
  const routes=Array.from({length:8192},(_,i)=>({...route,ioa:i+1,point:`up-${i+1}`}));
  assert.equal(controlRouteDraftIssue(routes,[target]),'');
  assert.equal(checkedControlRouteSnapshot({...snapshot,published:routes}).published.length,8192);
  assert.throws(()=>checkedControlRouteSnapshot({...snapshot,published:[...routes,{...route,ioa:8193,point:'extra'}]}));
});
