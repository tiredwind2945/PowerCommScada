import test from 'node:test';
import assert from 'node:assert/strict';
import {bytes, percent, duration, buildSegments, validateMetrics, createSystemInfoPoller} from '../features/system-info/system-info.mjs';
import {workspaceForPath, resolveRoute} from '../app/router.mjs';
import {permissionLabel, groupedPermissions} from '../features/identity/labels.mjs';
const metrics = () => ({schemaVersion:'1',generation:'run-1',latest:{filesystems:[],networks:[],blockDevices:[],processes:[]},samples:[]});
const ok = value => ({ok:true,json:async()=>value});
const settle = async () => {for(let i=0;i<8;i++)await Promise.resolve();};
function fixture(fetcher) {
  let id=0,states=[],expired=0; const tasks=new Map();
  const clock={setTimeout(fn,ms){tasks.set(++id,{fn,ms});return id;},clearTimeout(id){tasks.delete(id);}};
  const poller=createSystemInfoPoller({fetcher,clock,onState:s=>states.push(s),onExpired:()=>expired++,now:()=>10000});
  return {poller,tasks,states,get expired(){return expired;},get state(){return states.at(-1);}};
}
test('formats unavailable, zero, binary units and process time without faking zero',()=>{
 assert.equal(bytes(null),'不可用');assert.equal(bytes(undefined),'不可用');assert.equal(bytes('0'),'0 B');assert.equal(bytes('1073741824'),'1 GiB');assert.equal(percent(null),'不可用');assert.equal(percent(0),'0%');assert.equal(duration(90061),'1天 1小时 1分');
});
test('trend breaks at missing values and sampling gaps',()=>{
 const rows=[{ageSeconds:40,cpu:10},{ageSeconds:35,cpu:20},{ageSeconds:30,cpu:null},{ageSeconds:25,cpu:30},{ageSeconds:0,cpu:40}];
 const parts=buildSegments(rows,'cpu',100);assert.deepEqual(parts.map(p=>p.length),[2,1,1]);assert.equal(parts[0][0][1],97.2);
});
test('bounds service response and accepts first-sample missing rates',()=>{
 assert.equal(validateMetrics(metrics()).samples.length,0);assert.throws(()=>validateMetrics({...metrics(),samples:Array(181).fill({})}));assert.throws(()=>validateMetrics({...metrics(),latest:{...metrics().latest,networks:Array(65).fill({})}}));
});
test('system route reuses authorized maintenance workspace, independent of publishing',()=>{
 const context={systemInfoReadable:true,workspaces:[{id:'engineering',entryPath:'/engineering'}]};
 const registry={hostKind:'scada',authKind:'sessionCookie'};
 assert.equal(workspaceForPath(context,registry,'/system-info').id,'engineering');
 assert.equal(resolveRoute({registry,session:{},context,path:'/system-info',selectedWorkspaceId:'engineering'}).path,'/system-info');
 assert.equal(workspaceForPath({...context,systemInfoReadable:false},registry,'/system-info'),null);
 assert.equal(permissionLabel('system.info.read'),'查看系统信息');assert.equal(groupedPermissions(['system.info.read'])[0].id,'maintenance');
});
test('one request pair shared by refresh clicks; hide aborts and return refetches',async()=>{
 const calls=[];const f=fixture((url,options)=>{calls.push({url,options});return new Promise(()=>{});});
 f.poller.visible(true);f.poller.refresh();f.poller.refresh();assert.equal(calls.length,2);
 f.poller.visible(false);assert.ok(calls[0].options.signal.aborted);f.poller.visible(true);assert.equal(calls.length,4);f.poller.close();assert.ok(calls[2].options.signal.aborted);
});
test('successful polling schedules five seconds, disabling automatic preserves data',async()=>{
 const calls=[];const f=fixture(async path=>{calls.push(path);return ok(path.includes('metrics')?metrics():{schemaVersion:'1',generation:'run-1'});});
 f.poller.visible(true);await settle();assert.ok(f.state.metrics);assert.equal(f.state.busy,false);assert.equal([...f.tasks.values()][0].ms,5000);
 f.poller.automatic(false);assert.equal(f.tasks.size,0);assert.ok(f.state.metrics);await f.poller.refresh();assert.equal(calls.length,4);assert.equal(f.tasks.size,0);f.poller.close();
});
test('revocation clears all data and stops polling',async()=>{
 let denied=false;const f=fixture(async path=>denied?{ok:false,status:403}:ok(path.includes('metrics')?metrics():{schemaVersion:'1',generation:'run-1'}));
 f.poller.visible(true);await settle();assert.ok(f.state.metrics);denied=true;await f.poller.refresh();assert.equal(f.state.metrics,null);assert.equal(f.state.info,null);assert.equal(f.state.denied,true);assert.equal(f.state.automatic,false);assert.equal(f.tasks.size,0);f.poller.close();
});
test('expired session notifies host and retains no data',async()=>{
 const f=fixture(async()=>({ok:false,status:401}));f.poller.visible(true);await settle();assert.equal(f.expired,1);assert.equal(f.state.metrics,null);f.poller.close();
});
test('late successful pair after hide cannot install old data',async()=>{
 const resolvers=[];const f=fixture(()=>new Promise(resolve=>resolvers.push(resolve)));f.poller.visible(true);f.poller.visible(false);
 resolvers[0](ok({schemaVersion:'1',generation:'run-1'}));resolvers[1](ok(metrics()));await settle();assert.equal(f.state.metrics,undefined);f.poller.close();
});
test('changing window cancels old pair and requests new bounded window',async()=>{
 const calls=[];const f=fixture((path,options)=>{calls.push({path,options});return new Promise(()=>{});});
 f.poller.visible(true);f.poller.window(5);assert.ok(calls[0].options.signal.aborted);assert.equal(calls[3].path,'/api/v1/system/metrics?window=5m');f.poller.close();
});
test('mismatched service generations are discarded and retried',async()=>{
 const f=fixture(async path=>ok(path.includes('metrics')?metrics():{schemaVersion:'1',generation:'run-2'}));f.poller.visible(true);await settle();assert.equal(f.state.metrics,undefined);assert.match(f.state.error,/重新读取/);assert.equal([...f.tasks.values()][0].ms,5000);f.poller.close();
});
