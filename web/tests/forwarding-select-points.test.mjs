import test from 'node:test';
import assert from 'node:assert/strict';
import {webcrypto} from 'node:crypto';
import {createDestination, emptyConfiguration, validateConfiguration} from '../features/forwarding/model.mjs';
import {addSelectedPoints, describeIoaConflicts, readAllSelectedSources} from '../features/forwarding/select-points.mjs';

globalThis.crypto ||= webcrypto;
const point = (id, ioa) => ({id, name:id, type:'single_point', sourceStatus:'active', inputs:[{enabled:true,nodeId:'node-1',channelId:'ch-1',typeId:1,ioa}]});
function fixture() {
  const destination=createDestination('iec104Server','node-1');
  return {destination, configuration:{...emptyConfiguration('project-1'),destinations:[destination]}};
}

test('全选只加入当前点，保留现有映射及地址', () => {
  const {destination, configuration}=fixture();
  const first=addSelectedPoints(configuration,destination.destinationId,[point('p1',10)]);
  const second=addSelectedPoints(first,destination.destinationId,[point('p1',10),point('p2',11)]);
  assert.equal(second.mappings.length,2);
  assert.equal(second.mappings[0].mappingId,first.mappings[0].mappingId);
  assert.deepEqual(second.mappings.map(m=>m.iec104Address.ioa),[10,11]);
  assert.equal(configuration.mappings.length,0);
});

test('重复 IOA 时整体拒绝，不改变原配置', () => {
  const {destination, configuration}=fixture();
  assert.throws(()=>addSelectedPoints(configuration,destination.destinationId,[point('p1',7),point('p2',7)]),/p2.*p1.*7/);
  assert.equal(configuration.mappings.length,0);
});

test('手动产生的重复输出地址标明目标和两个点', () => {
  const {destination, configuration}=fixture();
  const next=addSelectedPoints(configuration,destination.destinationId,[point('p1',7),point('p2',8)]);
  next.mappings[1].iec104Address.ioa=7;
  assert.match(describeIoaConflicts(next,new Map([['p1','断路器'],['p2','隔离开关']]))[0],/断路器.*隔离开关.*7/);
});

test('全选跨页读取并核验每页修订版本', async () => {
  const client={sources:async ({afterPointId})=>afterPointId ? {revisionRowVersion:'2',points:[point('p2',2)],nextAfterPointId:''} : {revisionRowVersion:'2',points:[point('p1',1)],nextAfterPointId:'p1'}};
  assert.equal((await readAllSelectedSources(client,{revisionRowVersion:'2',nodeId:'node-1'})).length,2);
  await assert.rejects(readAllSelectedSources(client,{revisionRowVersion:'1',nodeId:'node-1'}),/草稿已变化/);
});

test('UDP 全选保留已有监控索引，新点使用未占用的索引', () => {
  const destination=createDestination('udpSender','node-1');
  Object.assign(destination.udpSender,{payloadProfileId:'ev8000.point.v1',stationId:0,timestampZone:'Asia/Shanghai',missingSourceTime:'sendTime'});
  const empty={...emptyConfiguration('project-1'),destinations:[destination]};
  const first=addSelectedPoints(empty,destination.destinationId,[point('p1',10)]);
  first.mappings[0].udpAddress.monitorIndex=2;
  const next=addSelectedPoints(first,destination.destinationId,[point('p1',10),point('p2',11),point('p3',12)]);
  assert.deepEqual(next.mappings.map(m=>m.udpAddress.monitorIndex),[2,1,3]);
});

test('二十万点快照生成完整映射，不能越过单目标上限', () => {
  const {destination, configuration}=fixture();
  const points=Array.from({length:200000},(_,index)=>point(`p${String(index).padStart(63,'0')}`,index+1));
  const next=addSelectedPoints(configuration,destination.destinationId,points);
  assert.equal(next.mappings.length,200000);
  assert.ok(Buffer.byteLength(JSON.stringify(next)) > 64 * 1024 * 1024);
  assert.deepEqual(validateConfiguration(next), []);
  assert.throws(()=>addSelectedPoints(next,destination.destinationId,[point('extra',200001)]),/200000/);
  assert.equal(next.mappings.length,200000);
});

test('全选快照取消或游标不前进时停止，不保留半份选择', async () => {
  const controller=new AbortController();controller.abort();let reads=0;
  await assert.rejects(readAllSelectedSources({sources:async()=>{reads++;return {};}},{revisionRowVersion:'2',nodeId:'node-1',signal:controller.signal}),{name:'AbortError'});assert.equal(reads,0);
  const client={sources:async()=>({revisionRowVersion:'2',points:[point('p1',1)],nextAfterPointId:'p1'})};
  await assert.rejects(readAllSelectedSources(client,{revisionRowVersion:'2',nodeId:'node-1'}),/未向前推进/);
});
