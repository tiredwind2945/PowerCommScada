import test from 'node:test';
import assert from 'node:assert/strict';
import {acquisitionPointTable,forwardingPointTable,readLocalPointTable,choosePointTableFile,writePointTable} from '../features/project/local-point-table-export.mjs';

const configuration={schemaVersion:1,
  channels:[{id:'c1',name:'通道/一',address:'10.0.0.1',port:2404,commonAddress:1},{id:'c2',name:'通道二',address:'10.0.0.2',port:2404,commonAddress:2,enabled:false}],
  points:[{id:'p2',channelId:'c2',name:'温度',type:'analog',address:8,typeId:13,unit:'℃',sourceOrder:2},{id:'p1',channelId:'c1',name:'=危险,"点"',type:'single_point',address:3,typeId:1,sourceOrder:1}],
  destinations:[{id:'d1',name:'104上送',protocol:'iec104Server',address:'0.0.0.0',port:2404,commonAddress:3},{id:'d2',name:'UDP',protocol:'udpSender',address:'10.0.0.9',port:9300}],
  mappings:[{id:'m2',destinationId:'d1',pointId:'p2',address:102,typeId:13,enabled:false,scale:2,offset:-1},{id:'m1',destinationId:'d1',pointId:'p1',address:101,typeId:1},{id:'m3',destinationId:'d2',pointId:'p2',key:'temperature',monitorIndex:42}]};
test('acquisition exports only the selected saved channel with escaped names',()=>{
  const result=acquisitionPointTable(configuration,'c1');
  assert.equal(result.name,'采集点表-通道_一.csv');assert.ok(result.content.startsWith('\uFEFF'));
  assert.match(result.content,/"'=危险,""点"""/);assert.match(result.content,/"3","1"/);assert.doesNotMatch(result.content,/温度|通道二/);
});
test('forwarding exports each mapping for the selected target, including source and output addresses and disabled states',()=>{
  const result=forwardingPointTable(configuration,'d1');
  assert.match(result.content,/"温度","遥测","℃","通道二","10\.0\.0\.2","2","8","13","104上送","iec104Server","0\.0\.0\.0","2404","3","102","13"/);
  assert.match(result.content,/"停用","启用","停用","启用","direct","2","-1"/);assert.doesNotMatch(result.content,/temperature/);
  const udp=forwardingPointTable(configuration,'d2');assert.match(udp.content,/"temperature","42"/);assert.doesNotMatch(udp.content,/104上送/);
});
test('rejects missing identities and unresolvable mapped sources',()=>{
  assert.throws(()=>acquisitionPointTable(configuration,'missing'),/采集通道已变化/);
  assert.throws(()=>forwardingPointTable({...configuration,points:[]},'d1'),/来源不完整/);
});
test('reads one authenticated snapshot and refuses changed versions or revoked sessions',async()=>{
  let calls=0;const fetchImpl=async(url,options)=>{calls++;assert.equal(url,'/api/forward-local/v1/configuration');assert.equal(options.credentials,'same-origin');return new Response(JSON.stringify({schemaVersion:1,ok:true,generation:'3',sha256:'a'.repeat(64),configuration}),{headers:{'Content-Type':'application/json'}});};
  await assert.rejects(readLocalPointTable({kind:'acquisition',id:'c1',generation:'2',fetchImpl}),/配置已变化/);
  assert.match((await readLocalPointTable({kind:'forwarding',id:'d2',generation:'3',fetchImpl})).content,/temperature/);
  await assert.rejects(readLocalPointTable({kind:'acquisition',id:'c1',generation:'3',fetchImpl,isCurrent:()=>false}),/会话或页面已经切换/);
  assert.equal(calls,2);
});
test('opens a save picker with the selected channel or target name and reports missing support',async()=>{
  let options;const handle={};const picker=async value=>{options=value;return handle;};
  assert.equal(await choosePointTableFile('acquisition','通道/一',picker),handle);
  assert.equal(options.suggestedName,'采集点表-通道_一.csv');assert.deepEqual(options.types[0].accept,{'text/csv':['.csv']});
  await choosePointTableFile('forwarding','上级',picker);assert.equal(options.suggestedName,'转发点表-上级.csv');
  assert.throws(()=>choosePointTableFile('acquisition','通道',null),/不支持选择保存位置/);
});
test('writes the selected file only while the original context is current',async()=>{
  const calls=[];let current=true;
  const handle={createWritable:async()=>({write:async blob=>calls.push(await blob.text()),close:async()=>calls.push('close'),abort:async()=>calls.push('abort')})};
  await writePointTable(handle,{content:'\uFEFF点表'},()=>current);assert.deepEqual(calls,['点表','close']);
  calls.length=0;current=false;await writePointTable(handle,{content:'not written'},()=>current);assert.deepEqual(calls,[]);
  current=true;const changing={createWritable:async()=>({write:async()=>{current=false;},close:async()=>calls.push('close'),abort:async()=>calls.push('abort')})};
  await writePointTable(changing,{content:'data'},()=>current);assert.deepEqual(calls,['abort']);
});
test('write errors abort the pending file and remain visible to the caller',async()=>{
  let aborted=false;const handle={createWritable:async()=>({write:async()=>{throw Error('磁盘写入失败');},close:async()=>{},abort:async()=>{aborted=true;}})};
  await assert.rejects(writePointTable(handle,{content:'data'}),/磁盘写入失败/);assert.equal(aborted,true);
});
