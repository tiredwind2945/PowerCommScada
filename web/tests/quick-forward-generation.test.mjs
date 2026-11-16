import test from 'node:test';
import assert from 'node:assert/strict';
import {prepareQuickForwarding,saveQuickForwarding,generateQuickForwarding,generateSimulationForwarding,unsupportedQuickCandidates,clearQuickForwarding} from '../workspaces/engineering/quick-forward-generation.mjs';
const context={projectId:'project',revisionId:'draft',actorUserId:'user',csrfToken:'token'};
function storage(){const data=new Map();return {getItem:k=>data.get(k)??null,setItem:(k,v)=>data.set(k,v),removeItem:k=>data.delete(k)};}
const point=i=>({id:`p${String(i).padStart(4,'0')}`,name:`点${i}`,type:i%2?'single_point':'analog',sourceStatus:'active',inputs:[{enabled:true,nodeId:'node',channelId:'channel',ioa:i+100,typeId:i%2?1:13}]});
function fixture(count=140){const points=Array.from({length:count},(_,i)=>point(i+1)),saved=[];return {saved,client:{draft:async()=>({revisionRowVersion:'3',configurationRowVersion:'0',configuration:{destinations:[],mappings:[]}}),sources:async({afterPointId,limit})=>{const start=afterPointId?points.findIndex(p=>p.id===afterPointId)+1:0,rows=points.slice(start,start+limit);return {revisionRowVersion:'3',points:rows,nextAfterPointId:start+limit<points.length?rows.at(-1).id:''};},save:async(...args)=>{saved.push(args);return {revisionRowVersion:'4'};}}};}
const settings={remoteAddress:'127.0.0.1',remotePort:9300,stationId:0};
test('unsupported semantic types are identified before generation',()=>{
  const rows=[{type:'single_point'},{type:'analog'},{type:'double_point',row:4},{type:'counter',row:5}];
  assert.deepEqual(unsupportedQuickCandidates(rows),rows.slice(2));
  assert.throws(()=>unsupportedQuickCandidates(null),/完整/);
});
test('one-click mapping numbers points from 1 in point-table order, not API order',async()=>{
  globalThis.sessionStorage=storage();const f=fixture(3);
  const candidates=[{pointId:'p0003'},{pointId:'p0001'},{pointId:'p0002'}];
  const result=await generateQuickForwarding(context,settings,candidates,()=>f.client);
  assert.equal(result.status,'saved');assert.equal(result.count,3);
  assert.deepEqual(f.saved[0][0].mappings.map(m=>[m.sourcePointId,m.udpAddress.monitorIndex]),[['p0001',2],['p0002',3],['p0003',1]]);
});
test('one-click mapping refuses incomplete or duplicate point-table order and never overwrites',async()=>{
  for(const candidates of [[{pointId:'p0001'}],[{pointId:'p0001'},{pointId:'p0001'}],[{pointId:'p0001'},{pointId:'other'}]]){
    globalThis.sessionStorage=storage();const f=fixture(2);
    await assert.rejects(generateQuickForwarding(context,settings,candidates,()=>f.client));assert.equal(f.saved.length,0);
  }
  globalThis.sessionStorage=storage();const f=fixture(2);f.client.draft=async()=>({configuration:{destinations:[{}],mappings:[]}});
  await assert.rejects(generateQuickForwarding(context,settings,[],()=>f.client),/其他转发协议|删除该目标/);assert.equal(f.saved.length,0);
});
test('reads all points, writes explicitly confirmed monitor indexes with both version guards',async()=>{globalThis.sessionStorage=storage();const f=fixture();const p=await prepareQuickForwarding(context,()=>f.client);assert.equal(p.points.length,140);await saveQuickForwarding(context,p,settings,p.points.map((_,i)=>i+1000),()=>f.client);const [cfg,cv,rv]=f.saved[0];assert.equal(cv,'0');assert.equal(rv,'3');assert.equal(cfg.destinations[0].udpSender.payloadProfileId,'ev8000.point.v1');assert.equal(cfg.destinations[0].udpSender.stationId,0);assert.equal(cfg.destinations[0].udpSender.missingSourceTime,'sendTime');assert.equal(cfg.mappings[0].udpAddress.monitorIndex,1000);assert.equal(cfg.mappings[1].udpAddress.monitorIndex,1001);assert.equal(cfg.destinations[0].enabled,true);});
test('quick forwarding supports more than the old 2048-point cap',async()=>{
  globalThis.sessionStorage=storage();const f=fixture(2100);
  const candidates=Array.from({length:2100},(_,i)=>({pointId:`p${String(i+1).padStart(4,'0')}`}));
  const result=await generateQuickForwarding(context,settings,candidates,()=>f.client);
  assert.equal(result.status,'saved');assert.equal(result.count,2100);
  assert.equal(f.saved[0][0].mappings.length,2100);
});
test('protects existing configuration and rejects duplicate indexes',async()=>{globalThis.sessionStorage=storage();const f=fixture(2);f.client.draft=async()=>({configuration:{destinations:[{}],mappings:[]}});assert.equal((await prepareQuickForwarding(context,()=>f.client)).status,'existing');const g=fixture(2),p=await prepareQuickForwarding(context,()=>g.client);await assert.rejects(saveQuickForwarding(context,p,settings,[1,1],()=>g.client),/互不重复/);assert.equal(g.saved.length,0);});
test('uncertain save remains pending and cannot be repeated',async()=>{globalThis.sessionStorage=storage();const f=fixture(1),p=await prepareQuickForwarding(context,()=>f.client);f.client.save=async()=>{throw Object.assign(Error('timeout'),{status:0});};await assert.rejects(saveQuickForwarding(context,p,settings,[1],()=>f.client),/结果未知/);await assert.rejects(saveQuickForwarding(context,p,settings,[1],()=>f.client),/上次转发保存结果/);});
test('explicit local simulation generates candidate mappings only for its bound project and node',async()=>{
  globalThis.sessionStorage=storage();const sim={projectId:'project',nodeId:'node',remoteAddress:'127.0.0.1',remotePort:9300},f=fixture(2);
  const result=await generateSimulationForwarding(context,sim,()=>f.client);assert.equal(result.status,'saved');assert.equal(result.count,2);
  const cfg=f.saved[0][0];assert.match(cfg.destinations[0].name,/模拟/);assert.equal(cfg.destinations[0].udpSender.remotePort,9300);
  assert.deepEqual(cfg.mappings.map(m=>m.udpAddress.monitorIndex),[0,1]);
  for(const change of [{projectId:'other'},{nodeId:'other'},{remoteAddress:'192.0.2.1'},{remotePort:65536}]){
    const g=fixture(2);await assert.rejects(generateSimulationForwarding(context,{...sim,...change},()=>g.client));assert.equal(g.saved.length,0);
  }
  const existing=fixture(1);existing.client.draft=async()=>({configuration:{destinations:[{}],mappings:[]}});
  assert.equal((await generateSimulationForwarding(context,sim,()=>existing.client)).status,'existing');assert.equal(existing.saved.length,0);
});
test('uncertain simulation save is not replayed',async()=>{
  globalThis.sessionStorage=storage();const f=fixture(1);let writes=0;f.client.save=async()=>{writes++;throw Object.assign(Error('timeout'),{status:0});};
  const sim={projectId:'project',nodeId:'node',remoteAddress:'127.0.0.1',remotePort:9300};
  await assert.rejects(generateSimulationForwarding(context,sim,()=>f.client),/结果未知/);
  await assert.rejects(generateSimulationForwarding(context,sim,()=>f.client),/上次转发保存结果/);assert.equal(writes,1);
});

test('reordered point tables preserve mapping identities, indexes and detailed send settings',async()=>{
  globalThis.sessionStorage=storage();const f=fixture(2);
  await generateQuickForwarding(context,settings,[{pointId:'p0002',monitorIndex:77},{pointId:'p0001',monitorIndex:0}],()=>f.client);
  const original=structuredClone(f.saved[0][0]);original.destinations[0].sendPolicy={mode:'periodic',deadband:0,intervalMs:2000,durable:false};
  f.client.draft=async()=>({revisionRowVersion:'3',configurationRowVersion:'1',configuration:original});
  await generateQuickForwarding(context,{...settings,remoteAddress:'127.0.0.2'},[{pointId:'p0001'},{pointId:'p0002'}],()=>f.client);
  const updated=f.saved[1][0];assert.deepEqual(updated.mappings,original.mappings);
  assert.equal(updated.destinations[0].destinationId,original.destinations[0].destinationId);
  assert.deepEqual(updated.destinations[0].sendPolicy,original.destinations[0].sendPolicy);
  assert.equal(updated.destinations[0].udpSender.remoteAddress,'127.0.0.2');
});
test('explicit indexes reserve their slots before filling missing indexes',async()=>{
  globalThis.sessionStorage=storage();const f=fixture(3);
  await generateQuickForwarding(context,settings,[{pointId:'p0001'},{pointId:'p0002',monitorIndex:1},{pointId:'p0003',monitorIndex:0}],()=>f.client);
  assert.deepEqual(f.saved[0][0].mappings.map(m=>m.udpAddress.monitorIndex),[2,1,0]);
});
test('changed or colliding explicit indexes and stale scope do not write',async()=>{
  globalThis.sessionStorage=storage();const f=fixture(2);
  await generateQuickForwarding(context,settings,[{pointId:'p0001',monitorIndex:10},{pointId:'p0002',monitorIndex:20}],()=>f.client);
  f.client.draft=async()=>({revisionRowVersion:'3',configurationRowVersion:'1',configuration:f.saved[0][0]});
  await assert.rejects(generateQuickForwarding(context,settings,[{pointId:'p0001',monitorIndex:11},{pointId:'p0002'}],()=>f.client),/由 10 变为 11/);
  await assert.rejects(generateQuickForwarding({...context,isCurrent:()=>false},settings,[{pointId:'p0001'},{pointId:'p0002'}],()=>f.client),/会话已切换/);
  assert.equal(f.saved.length,1);
});

const settings104={protocol:'iec104Server',listenAddress:'127.0.0.1',port:2404,commonAddress:5};
test('IEC 104 shortcut uses source IOAs and preserves the existing mapping and target identities',async()=>{
  globalThis.sessionStorage=storage();const f=fixture(2);
  const candidates=[{pointId:'p0002'},{pointId:'p0001'}];
  await generateQuickForwarding(context,settings104,candidates,()=>f.client);
  const original=structuredClone(f.saved[0][0]);
  assert.equal(original.destinations[0].protocol,'iec104Server');
  assert.deepEqual(original.mappings.map(m=>[m.sourcePointId,m.iec104Address.ioa,m.iec104Address.typeId]),[['p0001',101,1],['p0002',102,13]]);
  assert.equal(original.destinations[0].iec104Server.commonAddress,5);
  f.client.draft=async()=>({revisionRowVersion:'3',configurationRowVersion:'1',configuration:original});
  await generateQuickForwarding(context,{...settings104,port:2405},candidates.reverse(),()=>f.client);
  assert.deepEqual(f.saved[1][0].mappings,original.mappings);
  assert.equal(f.saved[1][0].destinations[0].destinationId,original.destinations[0].destinationId);
  assert.equal(f.saved[1][0].destinations[0].iec104Server.port,2405);
});
test('IEC 104 shortcut refuses incompatible points, duplicate IOAs and protocol replacement',async()=>{
  globalThis.sessionStorage=storage();const candidates=[{pointId:'p0001'},{pointId:'p0002'}];
  for(const mutate of [points=>points[1].inputs[0].typeId=11,points=>points[1].inputs[0].ioa=101]){
    const f=fixture(2),source=f.client.sources;
    f.client.sources=async args=>{const page=await source(args);mutate(page.points);return page;};
    await assert.rejects(generateQuickForwarding(context,settings104,candidates,()=>f.client));assert.equal(f.saved.length,0);
  }
  const f=fixture(2);await generateQuickForwarding(context,settings,candidates,()=>f.client);
  f.client.draft=async()=>({revisionRowVersion:'3',configurationRowVersion:'1',configuration:f.saved[0][0]});
  await assert.rejects(generateQuickForwarding(context,settings104,candidates,()=>f.client),/其他协议/);
  assert.equal(f.saved.length,1);
});
test('IEC 104 unknown result remains locked until the original operation is checked',async()=>{
  globalThis.sessionStorage=storage();const f=fixture(1);let writes=0;
  f.client.save=async()=>{writes++;throw Object.assign(Error('timeout'),{status:0});};
  await assert.rejects(generateQuickForwarding(context,settings104,[{pointId:'p0001'}],()=>f.client),/结果未知/);
  await assert.rejects(generateQuickForwarding(context,settings104,[{pointId:'p0001'}],()=>f.client),/上次转发保存结果/);
  assert.equal(writes,1);
});

test('multiple forwarding cards save independent targets and mappings',async()=>{
  globalThis.sessionStorage=storage();const f=fixture(2);
  const settingsList=[{...settings,remoteAddress:'192.0.2.10',stationId:1},{...settings,remoteAddress:'192.0.2.11',stationId:2,remotePort:9301}];
  const result=await generateQuickForwarding(context,settingsList,[{pointId:'p0001'},{pointId:'p0002'}],()=>f.client);
  assert.equal(result.status,'saved');
  const [cfg]=f.saved[0];
  assert.equal(cfg.schemaVersion,2);
  assert.equal(cfg.destinations.length,2);
  assert.equal(cfg.mappings.length,4);
  assert.deepEqual(cfg.destinations.map(d=>d.udpSender.remoteAddress),['192.0.2.10','192.0.2.11']);
  assert.deepEqual(cfg.destinations.map(d=>d.udpSender.stationId),[1,2]);
  for(const destination of cfg.destinations)
    assert.deepEqual(cfg.mappings.filter(m=>m.destinationId===destination.destinationId).map(m=>m.udpAddress.monitorIndex),[1,2]);
});
test('removing a forwarding card removes only that target and its mappings',async()=>{
  globalThis.sessionStorage=storage();const f=fixture(2);
  await generateQuickForwarding(context,[settings,{...settings,remoteAddress:'192.0.2.11'}],[{pointId:'p0001'},{pointId:'p0002'}],()=>f.client);
  const original=structuredClone(f.saved[0][0]);
  f.client.draft=async()=>({revisionRowVersion:'3',configurationRowVersion:'1',configuration:original});
  const kept=original.destinations[0];
  await generateQuickForwarding(context,[{...settings,destinationId:kept.destinationId,remoteAddress:'192.0.2.12'}],[{pointId:'p0001'},{pointId:'p0002'}],()=>f.client);
  const updated=f.saved[1][0];
  assert.equal(updated.destinations.length,1);
  assert.equal(updated.destinations[0].destinationId,kept.destinationId);
  assert.equal(updated.mappings.length,2);
  assert.ok(updated.mappings.every(m=>m.destinationId===kept.destinationId));
});

test('a new forwarding card is added instead of replacing the sole existing target',async()=>{
  globalThis.sessionStorage=storage();const f=fixture(2);
  await generateQuickForwarding(context,settings,[{pointId:'p0001'},{pointId:'p0002'}],()=>f.client);
  const original=structuredClone(f.saved[0][0]);
  f.client.draft=async()=>({revisionRowVersion:'3',configurationRowVersion:'1',configuration:original});
  const kept=original.destinations[0];
  await generateQuickForwarding(context,[
    {...settings,destinationId:kept.destinationId,newCard:false,remoteAddress:'192.0.2.12'},
    {...settings,newCard:true,remoteAddress:'192.0.2.13'}
  ],[{pointId:'p0001'},{pointId:'p0002'}],()=>f.client);
  const updated=f.saved[1][0];
  assert.equal(updated.destinations.length,2);
  assert.equal(updated.destinations[0].destinationId,kept.destinationId);
  assert.equal(updated.destinations[0].udpSender.remoteAddress,'192.0.2.12');
  assert.equal(updated.destinations[1].udpSender.remoteAddress,'192.0.2.13');
});

test('renaming an existing forwarding target is saved and survives later saves',async()=>{
  globalThis.sessionStorage=storage();const f=fixture(2);
  await generateQuickForwarding(context,settings,[{pointId:'p0001'},{pointId:'p0002'}],()=>f.client);
  const original=structuredClone(f.saved[0][0]),kept=original.destinations[0];
  f.client.draft=async()=>({revisionRowVersion:'3',configurationRowVersion:'1',configuration:original});
  await generateQuickForwarding(context,[{...settings,destinationId:kept.destinationId,name:'  1号接收端  '}],[{pointId:'p0001'},{pointId:'p0002'}],()=>f.client);
  assert.equal(f.saved[1][0].destinations[0].name,'1号接收端');
  f.client.draft=async()=>({revisionRowVersion:'3',configurationRowVersion:'1',configuration:f.saved[1][0]});
  await generateQuickForwarding(context,[{...settings,destinationId:kept.destinationId}],[{pointId:'p0001'},{pointId:'p0002'}],()=>f.client);
  assert.equal(f.saved[2][0].destinations[0].name,'1号接收端');
});

test('quick save fills an existing target back to every acquisition point',async()=>{
  globalThis.sessionStorage=storage();const f=fixture(4);
  const candidates=[{pointId:'p0001'},{pointId:'p0002'},{pointId:'p0003'},{pointId:'p0004'}];
  await generateQuickForwarding(context,settings,candidates,()=>f.client);
  const original=structuredClone(f.saved[0][0]),kept=original.destinations[0];
  // Legacy or manually edited drafts may contain a partial mapping set.
  original.mappings=original.mappings.filter(mapping=>['p0001','p0002'].includes(mapping.sourcePointId));
  f.client.draft=async()=>({revisionRowVersion:'3',configurationRowVersion:'1',configuration:original});
  const result=await generateQuickForwarding(context,{...settings,destinationId:kept.destinationId,remoteAddress:'192.0.2.9'},candidates,()=>f.client);
  assert.equal(result.count,4);
  assert.deepEqual(f.saved[1][0].mappings.map(mapping=>mapping.sourcePointId).sort(),['p0001','p0002','p0003','p0004']);
});

test('deleting every forwarding target writes an empty configuration',async()=>{
  globalThis.sessionStorage=storage();const f=fixture(2);
  await generateQuickForwarding(context,settings,[{pointId:'p0001'},{pointId:'p0002'}],()=>f.client);
  f.client.draft=async()=>({revisionRowVersion:'3',configurationRowVersion:'1',configuration:f.saved[0][0]});
  const result=await clearQuickForwarding(context,()=>f.client);
  assert.equal(result.status,'cleared');
  assert.equal(result.count,0);
  const [cfg,configurationRowVersion,revisionRowVersion]=f.saved[1];
  assert.deepEqual(cfg,{schemaVersion:2,projectId:'project',destinations:[],mappings:[],iec104Ranges:[]});
  assert.equal(configurationRowVersion,'1');
  assert.equal(revisionRowVersion,'3');
  f.client.draft=async()=>({configuration:{destinations:[],mappings:[]}});
  assert.equal((await clearQuickForwarding(context,()=>f.client)).status,'empty');
});
test('clearing a range-only forwarding configuration writes an empty configuration',async()=>{
  globalThis.sessionStorage=storage();const f=fixture(1);
  f.client.draft=async()=>({revisionRowVersion:'3',configurationRowVersion:'1',configuration:{destinations:[],mappings:[],iec104Ranges:[{rangeId:'r1'}]}});
  const result=await clearQuickForwarding(context,()=>f.client);
  assert.equal(result.status,'cleared');
  const [cfg]=f.saved[0];
  assert.deepEqual(cfg,{schemaVersion:2,projectId:'project',destinations:[],mappings:[],iec104Ranges:[]});
});

test('quick forwarding accepts 200000 source points and rejects 200001',async()=>{
  globalThis.sessionStorage=storage();
  for(const count of [200000,200001]){
    let offset=0;const client={draft:async()=>({revisionRowVersion:'3',configurationRowVersion:'0',configuration:{destinations:[],mappings:[]}}),sources:async()=>{
      const n=Math.min(128,count-offset);offset+=n;return {revisionRowVersion:'3',points:Array.from({length:n},()=>point(1)),nextAfterPointId:offset<count?String(offset):''};
    }};
    if(count===200000)assert.equal((await prepareQuickForwarding(context,()=>client)).points.length,count);
    else await assert.rejects(prepareQuickForwarding(context,()=>client),/200000/);
  }
});
