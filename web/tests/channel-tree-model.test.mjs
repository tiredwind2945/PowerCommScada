import test from 'node:test';
import assert from 'node:assert/strict';
import {channelConnectivity,channelTreeObservation} from '../features/data/channel-tree-model.mjs';

const row={channelId:'channel',state:'running',receivedPoints:'123',lastReceiveTime:'2026-11-10T10:00:00Z'};
const runtime={started:100,result:{nodes:[{nodeId:'node',outputs:[{destinationId:'out',channelId:'output'}],observation:{status:'current',validForMillis:6000,runtimeStatistics:[row,{channelId:'output',state:'running',failedRequests:'0',submittedRequests:'8',lastSubmitTime:null,udp:null}]}}]}};
const inputs={channels:[{id:'channel',nodeId:'node',enabled:true,settings:{remoteAddress:'192.0.2.1',port:2404,commonAddress:1}}]};
test('采集节点只使用同节点的有效观测，过期后不再显示运行中',()=>{
  const current=channelTreeObservation({nodeId:'node',channelId:'channel',runtime,inputs,now:1000});
  assert.equal(current.label,'运行中');assert.match(current.details.join(' '),/192.0.2.1:2404/);assert.match(current.details.join(' '),/累计接收 123/);
  const stale=channelTreeObservation({nodeId:'node',channelId:'channel',runtime,inputs,now:7000});
  assert.equal(stale.label,'待核验');assert.match(stale.details.join(' '),/上次观测/);
  assert.equal(channelTreeObservation({nodeId:'other',channelId:'channel',runtime,inputs,now:1000}).label,'待核验');
  const unavailable=structuredClone(runtime);unavailable.result.nodes[0].observation.runtimeStatistics[0].state='unavailable';
  assert.equal(channelTreeObservation({nodeId:'node',channelId:'channel',runtime:unavailable,inputs,now:1000}).tone,'unknown');
  assert.equal(channelTreeObservation({nodeId:'node',channelId:'channel',runtime,inputs:{channels:[{...inputs.channels[0],enabled:false}]},now:1000}).label,'已停用');
});
test('转发状态与目标对应，失败和提交统计不声称对端接收',()=>{
  const destination={destinationId:'out',enabled:true,protocol:'iec104Server',iec104Server:{listenAddress:'127.0.0.1',port:2404,commonAddress:1}};
  const result=channelTreeObservation({nodeId:'node',destination,runtime,now:1000});
  assert.equal(result.label,'运行中');assert.match(result.details.join(' '),/监听 127.0.0.1:2404/);assert.match(result.details.join(' '),/不代表上级已收到/);
  const blocked=structuredClone(runtime);blocked.result.nodes[0].observation.runtimeStatistics[1].failedRequests='1';blocked.result.nodes[0].observation.runtimeStatistics[1].submittedRequests='0';
  assert.equal(channelTreeObservation({nodeId:'node',destination,runtime:blocked,now:1000}).label,'输出受阻');
});
test('筛选只使用明确的新鲜状态，停用、连接中和未知状态不当作离线',()=>{
  assert.equal(channelConnectivity('running'),'online');
  for(const state of ['disconnected','stopped','error'])assert.equal(channelConnectivity(state),'offline');
  for(const state of ['connecting','initializing','unavailable',undefined,'outputBlocked'])assert.equal(channelConnectivity(state),'unknown');
  assert.equal(channelConnectivity('running',true),'unknown');
  assert.equal(channelTreeObservation({nodeId:'node',channelId:'channel',runtime,inputs,now:7000}).connectivity,'unknown');
  const dest={destinationId:'out',enabled:true,protocol:'iec104Server',iec104Server:{listenAddress:'127.0.0.1',port:2404}};
  const local=channelTreeObservation({nodeId:'node',destination:dest,localState:'running'});
  assert.equal(local.connectivity,'online');assert.match(local.details.join(' '),/不代表上级已连接/);
  assert.equal(channelTreeObservation({nodeId:'node',destination:{...dest,enabled:false},localState:'stopped'}).connectivity,'unknown');
});
test('通道摘要使用配置地址和同通道有效观测的最近接收时间',()=>{
  const result=channelTreeObservation({nodeId:'node',channelId:'channel',runtime,inputs,now:1000});
  assert.equal(result.summary.address,'采集地址 192.0.2.1:2404');
  assert.equal(result.summary.recentLabel,'最近接收');assert.match(result.summary.recentValue,/18:00:00/);
  const stale=channelTreeObservation({nodeId:'node',channelId:'channel',runtime,inputs,now:7000});
  assert.equal(stale.summary.recentValue,'待核验');
  const other=channelTreeObservation({nodeId:'other',channelId:'channel',runtime,inputs,now:1000});
  assert.equal(other.summary.address,'地址待核验');assert.equal(other.summary.recentValue,'待核验');
  const noTime=structuredClone(runtime);noTime.result.nodes[0].observation.runtimeStatistics[0].lastReceiveTime=null;
  assert.equal(channelTreeObservation({nodeId:'node',channelId:'channel',runtime:noTime,inputs,now:1000}).summary.recentValue,'暂无记录');
});
test('转发摘要显示目标地址与提交或发送时间，不显示接收',()=>{
  const target={destinationId:'out',protocol:'iec104Server',iec104Server:{listenAddress:'127.0.0.1',port:2404}};
  const result=channelTreeObservation({nodeId:'node',destination:target,runtime,now:1000});
  assert.equal(result.summary.address,'监听 127.0.0.1:2404');assert.equal(result.summary.recentLabel,'最近提交');assert.equal(result.summary.recentValue,'暂无记录');
});

test('总览统计按通道和新鲜度显示原始计数，区分接收、提交与本机发送',()=>{
  const sample=structuredClone(runtime);sample.result.nodes[0].observation.runtimeStatistics[0].receivedPoints='9007199254740993';
  const current=channelTreeObservation({nodeId:'node',channelId:'channel',runtime:sample,inputs,now:1000}).summary;
  assert.equal(current.quantityValue,'9,007,199,254,740,993 点值');assert.equal(current.quantityLabel,'累计接收');assert.equal(current.commonAddress,1);assert.equal(current.failureValue,'—');
  const stale=channelTreeObservation({nodeId:'node',channelId:'channel',runtime:sample,inputs,now:7000}).summary;
  assert.equal(stale.quantityValue,'待核验');assert.equal(stale.recentValue,'待核验');
  const destination={destinationId:'out',protocol:'udpSender',udpSender:{remoteAddress:'192.0.2.2',remotePort:9000}};
  sample.result.nodes[0].observation.runtimeStatistics[1].udp={sentDatagrams:'1234',rejectedRequests:'2',lastSendTime:'2026-11-13T10:00:00Z'};
  const output=channelTreeObservation({nodeId:'node',destination,runtime:sample,now:1000}).summary;
  assert.equal(output.protocolLabel,'UDP');assert.equal(output.quantityLabel,'本机已发送');assert.equal(output.quantityValue,'1,234 个数据报');assert.equal(output.failureValue,'2 次');assert.equal(output.failureLabel,'拒绝');assert.equal(output.recentLabel,'最近发送');
  const outputStale=channelTreeObservation({nodeId:'node',destination,runtime:sample,now:7000}).summary;
  assert.equal(outputStale.quantityValue,'待核验');assert.equal(outputStale.failureValue,'待核验');
});
