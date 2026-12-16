import test from 'node:test';
import assert from 'node:assert/strict';
import {webcrypto} from 'node:crypto';
import {createDestination, emptyConfiguration, validateConfiguration} from '../features/forwarding/model.mjs';
import {addSelectedPoints, applyIec104ChannelBatch, insertIec104ForwardPoint, verifyInsertedForwardMappings, describeIoaConflicts, nextIec104OutputIoa, planIec104ChannelBatch, readAllSelectedSources, readChannelBatchSources} from '../features/forwarding/select-points.mjs';

globalThis.crypto ||= webcrypto;
const point = (id, ioa) => ({id, name:id, type:'single_point', sourceStatus:'active', inputs:[{enabled:true,nodeId:'node-1',channelId:'ch-1',typeId:1,ioa}]});
function fixture() {
  const destination=createDestination('iec104Server','node-1');
  return {destination, configuration:{...emptyConfiguration('project-1'),destinations:[destination]}};
}

test('本机遥信遥测分别建议当前目标的续号，包含停用点', () => {
  const {destination, configuration}=fixture();
  assert.equal(nextIec104OutputIoa([],destination.destinationId,'signal'),1);
  assert.equal(nextIec104OutputIoa([],destination.destinationId,'analog'),1);
  const next=addSelectedPoints(configuration,destination.destinationId,[point('a',8),point('b',3)]);
  next.mappings[0].enabled=false;
  next.mappings.push({destinationId:'other',iec104Address:{ioa:999}});
  assert.equal(nextIec104OutputIoa(next.mappings,destination.destinationId,'signal'),9);
  assert.equal(nextIec104OutputIoa(next.mappings,destination.destinationId,'analog'),1);
  next.mappings.push({destinationId:destination.destinationId,expectedPointType:'analog',iec104Address:{ioa:20}});
  assert.equal(nextIec104OutputIoa(next.mappings,destination.destinationId,'analog'),21);
  assert.equal(nextIec104OutputIoa(next.mappings,destination.destinationId,'signal'),9);
  next.mappings[0].iec104Address.ioa=0xffffff;
  assert.equal(nextIec104OutputIoa(next.mappings,destination.destinationId,'signal'),0x1000000);
});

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

test('按通道顺序和采集 IOA 连续分配，仅新增点，保留已有映射', () => {
  const {destination, configuration}=fixture();
  const old=addSelectedPoints(configuration,destination.destinationId,[point('old',40)]);
  const onChannel=(id,ioa,channelId,type='single_point')=>({...point(id,ioa),type,inputs:[{...point(id,ioa).inputs[0],channelId,typeId:type==='analog'?13:1}]});
  const points=[onChannel('b2',2,'ch-2'),onChannel('a2',2,'ch-1'),onChannel('a1',1,'ch-1'),onChannel('b1',1,'ch-2')];
  const options={channelIds:['ch-1','ch-2'],points,pointType:'signal',startIoa:1};
  const {configuration:next,plan}=applyIec104ChannelBatch(old,destination.destinationId,options);
  assert.deepEqual(plan.rows.map(row=>[row.point.id,row.outputIoa]),[['a1',1],['a2',2],['b1',3],['b2',4]]);
  assert.deepEqual(next.mappings[0],old.mappings[0]);assert.equal(old.mappings.length,1);
  assert.deepEqual(next.mappings.slice(1).map(row=>row.iec104Address.ioa),[1,2,3,4]);
  assert.deepEqual(validateConfiguration(next),[]);
});

test('批量预览检查现有地址、区间、溢出和来源范围，失败不修改原配置', () => {
  const {destination, configuration}=fixture();
  const existing=addSelectedPoints(configuration,destination.destinationId,[point('old',2)]);
  const args={destination,mappings:existing.mappings,channelIds:['ch-1'],points:[point('new',2)],pointType:'signal',startIoa:2};
  assert.throws(()=>planIec104ChannelBatch(args),/IOA 2.*冲突/);
  assert.throws(()=>planIec104ChannelBatch({...args,mappings:[],ranges:[{destinationId:destination.destinationId,firstOutputIoa:2,firstInputIoa:1,lastInputIoa:1}]}),/IOA 2.*冲突/);
  assert.throws(()=>planIec104ChannelBatch({...args,mappings:[],startIoa:0xffffff,points:[point('a',1),point('b',2)]}),/地址上限/);
  assert.throws(()=>planIec104ChannelBatch({...args,mappings:[],channelIds:['other']}),/不属于所选通道/);
  assert.equal(existing.mappings.length,1);assert.equal(existing.mappings[0].iec104Address.ioa,2);
});

test('遥信范围保留双点语义并跳过禁用与已选点', () => {
  const {destination, configuration}=fixture();
  const existing=addSelectedPoints(configuration,destination.destinationId,[point('old',40)]);
  const double={...point('double',3),type:'double_point',inputs:[{...point('double',3).inputs[0],typeId:3}]};
  const disabled={...point('disabled',4),sourceStatus:'disabled',inputs:[{...point('disabled',4).inputs[0],enabled:false}]};
  const result=planIec104ChannelBatch({destination,mappings:existing.mappings,channelIds:['ch-1'],points:[point('old',40),point('new',1),double,disabled],pointType:'signal',startIoa:1});
  assert.deepEqual(result.rows.map(row=>[row.point.id,row.outputIoa]),[['new',1],['double',2]]);
  assert.equal(result.alreadySelected,1);assert.equal(result.skipped,1);
});

test('按通道跨页读取，保持指定点类型并拒绝中途变化', async () => {
  const calls=[];const client={sourcePage:async options=>{calls.push(options);const count=options.pointType==='double_point'?0:options.channelId==='ch-1'?101:1;const n=options.pageNumber===1?Math.min(100,count):1;return {revisionRowVersion:'2',pageNumber:options.pageNumber,totalCount:count,totalPages:Math.max(1,Math.ceil(count/100)),points:Array.from({length:n},(_,i)=>point(`${options.channelId}-${options.pageNumber}-${i}`,i+1))};}};
  const values=await readChannelBatchSources(client,{revisionRowVersion:'2',nodeId:'node-1',channelIds:['ch-1','ch-2'],pointType:'signal'});
  assert.equal(values.length,102);assert.deepEqual(calls.map(c=>[c.channelId,c.pageNumber,c.pointType]),[['ch-1',1,'single_point'],['ch-1',2,'single_point'],['ch-1',1,'double_point'],['ch-2',1,'single_point'],['ch-2',1,'double_point']]);
  const changed={sourcePage:async options=>({...await client.sourcePage(options),revisionRowVersion:'3'})};
  await assert.rejects(readChannelBatchSources(changed,{revisionRowVersion:'2',nodeId:'node-1',channelIds:['ch-1'],pointType:''}),/已变化/);
});

test('本机批量预览使用 400 点分页，并保留版本核对', async () => {
  const calls=[];const client={batchPageSize:400,sourcePage:async options=>{calls.push(options);const n=options.pageNumber===1?400:1;return {revisionRowVersion:'2',pageNumber:options.pageNumber,totalCount:401,totalPages:2,points:Array.from({length:n},(_,i)=>point(`p-${options.pageNumber}-${i}`,i+1))};}};
  const values=await readChannelBatchSources(client,{revisionRowVersion:'2',nodeId:'node-1',channelIds:['ch-1'],pointType:''});
  assert.equal(values.length,401);assert.deepEqual(calls.map(call=>call.pageSize),[400,400]);
});

test('本机编号按原点表顺序而非地址或标识，缺失或重复序号拒绝', () => {
  const {destination, configuration}=fixture();
  const points=[{...point('a',1),sourceOrder:3,sourceSheet:'yx',sourceSheetOrder:1},{...point('z',99),sourceOrder:1,sourceSheet:'yx',sourceSheetOrder:1},{...point('m',2),sourceOrder:2,sourceSheet:'yx',sourceSheetOrder:1}];
  const args={destination,mappings:configuration.mappings,channelIds:['ch-1'],points,pointType:'signal',startIoa:10,useSourceOrder:true};
  assert.deepEqual(planIec104ChannelBatch(args).rows.map(row=>[row.point.id,row.outputIoa]),[['z',10],['m',11],['a',12]]);
  assert.throws(()=>planIec104ChannelBatch({...args,points:[point('old',7)]}),/顺序不完整/);
  assert.throws(()=>planIec104ChannelBatch({...args,points:[points[0],{...points[1],sourceOrder:3}]}),/顺序不完整/);
});

test('本机按点表顺序选择时读取通道全部类型，确保能发现缺失顺序', async () => {
  const calls=[];const client={sourcePage:async options=>{calls.push(options);return {revisionRowVersion:'1',pageNumber:1,totalCount:0,totalPages:1,points:[]};}};
  await readChannelBatchSources(client,{revisionRowVersion:'1',nodeId:'node-1',channelIds:['ch-1'],pointType:'signal',allTypesForOrder:true});
  assert.deepEqual(calls.map(call=>call.pointType),['']);
});


test('不同工作表各自从 1 编号，并按工作表顺序处理', () => {
  const {destination, configuration}=fixture();
  const points=[{...point('later',1),sourceOrder:1,sourceSheet:'B',sourceSheetOrder:2},{...point('first',20),sourceOrder:1,sourceSheet:'A',sourceSheetOrder:1}];
  const args={destination,mappings:configuration.mappings,channelIds:['ch-1'],points,pointType:'signal',startIoa:1,useSourceOrder:true};
  assert.deepEqual(planIec104ChannelBatch(args).rows.map(row=>row.point.id),['first','later']);
});

test('插入参考点之后并只顺延同类型后续输出地址',()=>{
 const {destination,configuration}=fixture();const existing=addSelectedPoints(configuration,destination.destinationId,[point('a',1),point('b',2),point('c',4)]);
 const original=structuredClone(existing);const inserted=insertIec104ForwardPoint(existing,destination.destinationId,existing.mappings[0].mappingId,point('new',88));
 assert.deepEqual(inserted.configuration.mappings.map(m=>[m.sourcePointId,m.iec104Address.ioa]),[['a',1],['b',3],['c',5],['new',2]]);
 assert.equal(inserted.shifted,2);assert.deepEqual(existing,original);
});
test('插入遇到其他类型、区间或地址上限冲突时不改变原配置',()=>{
 const {destination,configuration}=fixture();const signal=point('s',1),analog={...point('a',2),type:'analog',inputs:[{...point('a',2).inputs[0],typeId:13}]};
 const existing=addSelectedPoints(configuration,destination.destinationId,[signal,analog]);const original=structuredClone(existing),ref=existing.mappings[0].mappingId;
 assert.throws(()=>insertIec104ForwardPoint(existing,destination.destinationId,ref,point('new',10)),/冲突/);assert.deepEqual(existing,original);
 existing.mappings[1].iec104Address.ioa=5;existing.iec104Ranges=[{destinationId:destination.destinationId,firstOutputIoa:2,firstInputIoa:1,lastInputIoa:1}];
 assert.throws(()=>insertIec104ForwardPoint(existing,destination.destinationId,ref,point('new',10)),/冲突/);
 existing.iec104Ranges=[];existing.mappings[0].iec104Address.ioa=0xffffff;assert.throws(()=>insertIec104ForwardPoint(existing,destination.destinationId,ref,point('new',10)),/上限/);
});
test('插入拒绝已转发点、不同类型和失效参考点',()=>{
 const {destination,configuration}=fixture();const existing=addSelectedPoints(configuration,destination.destinationId,[point('a',1)]),ref=existing.mappings[0].mappingId;
 assert.throws(()=>insertIec104ForwardPoint(existing,destination.destinationId,ref,point('a',1)),/已经加入/);
 const analog={...point('b',2),type:'analog',inputs:[{...point('b',2).inputs[0],typeId:13}]};assert.throws(()=>insertIec104ForwardPoint(existing,destination.destinationId,ref,analog),/同类型/);
 assert.throws(()=>insertIec104ForwardPoint(existing,destination.destinationId,'missing',point('c',3)),/参考/);
});

test('插入回读要求同一目标全部映射及输出地址一致',()=>{
 const {destination,configuration}=fixture();const initial=addSelectedPoints(configuration,destination.destinationId,[point('a',1),point('b',2)]);
 const next=insertIec104ForwardPoint(initial,destination.destinationId,initial.mappings[0].mappingId,point('new',3)).configuration;
 const readback=structuredClone(next);readback.mappings.reverse();assert.equal(verifyInsertedForwardMappings(next,readback,destination.destinationId),true);
 readback.mappings.find(m=>m.sourcePointId==='b').iec104Address.ioa=2;assert.equal(verifyInsertedForwardMappings(next,readback,destination.destinationId),false);
 readback.mappings.pop();assert.equal(verifyInsertedForwardMappings(next,readback,destination.destinationId),false);
});

test('插入不改变其他目标映射及目标的不同类型点',()=>{
 const {destination,configuration}=fixture();const other=createDestination('iec104Server','node-1');const withTargets={...configuration,destinations:[destination,other]};
 const analog={...point('analog',9),type:'analog',inputs:[{...point('analog',9).inputs[0],typeId:13}]};
 const first=addSelectedPoints(withTargets,destination.destinationId,[point('a',1),point('b',2),analog]);const both=addSelectedPoints(first,other.destinationId,[point('other',2)]);const before=structuredClone(both);
 const result=insertIec104ForwardPoint(both,destination.destinationId,both.mappings[0].mappingId,point('new',44));
 assert.deepEqual(result.configuration.mappings.find(m=>m.sourcePointId==='other'),before.mappings.find(m=>m.sourcePointId==='other'));
 assert.deepEqual(result.configuration.mappings.find(m=>m.sourcePointId==='analog'),before.mappings.find(m=>m.sourcePointId==='analog'));
 assert.equal(result.configuration.mappings.find(m=>m.sourcePointId==='b').iec104Address.ioa,3);
});


test('平台跨页按服务端原件索引补齐顺序，索引只在通道第一页读取',async()=>{
 const calls=[];const client={supportsOriginalOrder:true,sourcePage:async options=>{calls.push(options);const n=options.pageNumber===1?100:1;return {revisionRowVersion:'4',pageNumber:options.pageNumber,totalPages:2,totalCount:101,points:Array.from({length:n},(_,i)=>point(`p${(options.pageNumber-1)*100+i}`,i+1)),...(options.includeOriginalOrder?{originalOrder:Array.from({length:101},(_,i)=>({pointId:`p${i}`,sourceOrder:i+1,sourceSheet:'原表',sourceSheetOrder:1,fileName:'points.csv',sourceRow:i+2}))}:{})};}};
 const points=await readChannelBatchSources(client,{revisionRowVersion:'4',nodeId:'node-1',channelIds:['ch-1'],pointType:'signal',allTypesForOrder:true});
 assert.equal(points[100].sourceOrder,101);assert.equal(points[100].sourceFileName,'points.csv');assert.equal(calls[0].includeOriginalOrder,true);assert.equal(calls[1].includeOriginalOrder,undefined);
});

test('MMS sources use a distinct generated IEC 104 output, not a fabricated input IOA', () => {
  const {destination,configuration}=fixture();
  const signal={...point('mms',1),sourceSheet:'SCL',sourceSheetOrder:1,sourceOrder:1,
    inputs:[{protocol:'iec61850',mmsType:'single_point',reference:'LD0/LLN0$ST$Mod$stVal',enabled:true,nodeId:'node-1',channelId:'mms-channel'}]};
  const analog={...signal,id:'mms-a',type:'analog',sourceOrder:2,
    inputs:[{...signal.inputs[0],mmsType:'analog',reference:'LD0/LLN0$MX$AnIn$mag$f'}]};
  const added=addSelectedPoints(configuration,destination.destinationId,[point('a',51),signal,analog]);
  assert.deepEqual(added.mappings.map(m=>[m.iec104Address.ioa,m.iec104Address.typeId]),[[51,1],[52,1],[53,13]]);
  const {configuration:batch}=applyIec104ChannelBatch(configuration,destination.destinationId,{channelIds:['mms-channel'],points:[analog,signal],pointType:'',useSourceOrder:true,startIoa:100});
  assert.deepEqual(batch.mappings.map(m=>[m.iec104Address.ioa,m.iec104Address.typeId]),[[100,1],[101,13]]);
  assert.equal(signal.inputs[0].ioa,undefined);
});
