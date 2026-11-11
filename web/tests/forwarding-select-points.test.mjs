import test from 'node:test';
import assert from 'node:assert/strict';
import {webcrypto} from 'node:crypto';
import {createDestination, emptyConfiguration} from '../features/forwarding/model.mjs';
import {addSelectedPoints, describeIoaConflicts, readAllSelectedSources} from '../features/forwarding/select-points.mjs';
import {readSourcePageIndex, SOURCE_PAGE_SIZE} from '../features/forwarding/source-pages.mjs';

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

test('四万点快照生成完整映射，不能越过单目标上限', () => {
  const {destination, configuration}=fixture();
  const points=Array.from({length:40000},(_,index)=>point(`p${index}`,index+1));
  const next=addSelectedPoints(configuration,destination.destinationId,points);
  assert.equal(next.mappings.length,40000);
  assert.throws(()=>addSelectedPoints(next,destination.destinationId,[point('extra',40001)]),/40000/);
  assert.equal(next.mappings.length,40000);
});

test('分页索引保留完整页边界与过滤条件，不缓存点内容', async () => {
  const calls = [], progress = [];
  const pages = [
    {revisionRowVersion:'2', points:[point('p1',1),point('p2',2)], nextAfterPointId:'p2'},
    {revisionRowVersion:'2', points:[point('p3',3)], nextAfterPointId:'p3'},
    {revisionRowVersion:'2', points:[point('p4',4)], nextAfterPointId:''}
  ];
  const client = {sources:async query => {calls.push(query); return pages[calls.length];}};
  const result = await readSourcePageIndex(client, {firstPage:pages[0], query:{nodeId:'node-1',q:'点'},revisionRowVersion:'2',onProgress:count=>progress.push(count)});
  assert.deepEqual(result, {cursors:['','p2','p3'], count:4});
  assert.deepEqual(calls, ['p2','p3'].map(afterPointId=>({afterPointId,nodeId:'node-1',q:'点',limit:SOURCE_PAGE_SIZE})));
  assert.deepEqual(progress,[2,3,4]);
});

test('统计期间修订变化、游标不前进与取消均停止，不返回错误总页数', async () => {
  const firstPage = {revisionRowVersion:'2',points:[point('p1',1)],nextAfterPointId:'p1'};
  const args = {firstPage,query:{nodeId:'node-1',q:''},revisionRowVersion:'2'};
  await assert.rejects(readSourcePageIndex({sources:async()=>({...firstPage,revisionRowVersion:'3'})},args),error=>error.status===409);
  await assert.rejects(readSourcePageIndex({sources:async()=>firstPage},args),/未向前推进/);
  const controller = new AbortController();controller.abort();
  let reads = 0;
  await assert.rejects(readSourcePageIndex({sources:async()=>{reads++;return firstPage;}},{...args,signal:controller.signal}),{name:'AbortError'});
  assert.equal(reads,0);
});
