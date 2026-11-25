import test from 'node:test';
import assert from 'node:assert/strict';
import {acquisitionPointTable,forwardingPointTable,readLocalPointTable,readDraftAcquisitionPointTable,readDraftForwardingPointTable,choosePointTableFile,writePointTable} from '../features/project/local-point-table-export.mjs';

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

test('平台采集导出读取完整草稿并复核工程版本',async()=>{
  const source={channelId:'c1',name:'通道一',remoteAddress:'10.0.0.1',port:2404,commonAddress:1};
  const calls=[];const pointClient={page:async(revisionId,options)=>{calls.push([revisionId,options]);const count=options.pageNumber===1?100:1;return {revisionRowVersion:'4',pageNumber:options.pageNumber,totalCount:101,totalPages:2,points:Array.from({length:count},(_,i)=>({id:`p${options.pageNumber}-${i}`,name:`点${options.pageNumber}-${i}`,type:'single_point',unit:'',inputs:[{channelId:'c1',ioa:i+1,typeId:1,enabled:true}]}))};}};
  const setupClient={read:async()=>({revisionRowVersion:'4',setupRowVersion:'2'})};
  const args={source,revisionId:'r1',revisionRowVersion:'4',setupRowVersion:'2',pointClient,setupClient};
  const result=await readDraftAcquisitionPointTable(args);
  assert.match(result.content,/点2-0/);assert.equal(result.content.split('\r\n').length,102);
  assert.deepEqual(calls.map(([,options])=>[options.pageNumber,options.channelId,options.expectedRevisionRowVersion]),[[1,'c1','4'],[2,'c1','4']]);
  await assert.rejects(readDraftAcquisitionPointTable({...args,setupClient:{read:async()=>({revisionRowVersion:'5',setupRowVersion:'2'})}}),/草稿已变化/);
  await assert.rejects(readDraftAcquisitionPointTable({...args,pointClient:{page:async()=>({revisionRowVersion:'5',pageNumber:1,totalCount:0,totalPages:1,points:[]})}}),/点表已变化/);
  await assert.rejects(readDraftAcquisitionPointTable({...args,pointClient:{page:async()=>({revisionRowVersion:'4',pageNumber:1,totalCount:1,totalPages:1,points:[{id:'p',inputs:[]}]})}}),/来源不唯一/);
});

test('平台转发导出核对目标、来源和草稿，支持采集点及计算点',async()=>{
  const draft={revisionId:'r1',revisionRowVersion:'4',configurationRowVersion:'2',contentSha256:'a'.repeat(64),configuration:{destinations:[{destinationId:'d1',name:'上送',nodeId:'n1',protocol:'iec104Server',enabled:true,iec104Server:{listenAddress:'0.0.0.0',port:2404,commonAddress:3}}],iec104Ranges:[],mappings:[{mappingId:'m1',destinationId:'d1',sourcePointId:'p1',expectedPointType:'single_point',enabled:true,operation:'direct',scale:1,offset:0,iec104Address:{ioa:101,typeId:1}},{mappingId:'m2',destinationId:'d1',sourcePointId:'p2',sourceKind:'calculated',expectedPointType:'analog',enabled:true,operation:'direct',scale:1,offset:0,iec104Address:{ioa:102,typeId:13}}]}};
  const sourcePoints=[{id:'p1',name:'开关',type:'single_point',unit:'',inputs:[{channelId:'c1',nodeId:'n1',enabled:true,ioa:8,typeId:1}]},{id:'p2',name:'计算值',type:'analog',unit:'℃',sourceKind:'calculated',inputs:[]}];
  const setup={revisionRowVersion:'4',setupRowVersion:'3',generationInputCurrent:true,setup:{sources:[{channelId:'c1',nodeId:'n1',name:'通道',remoteAddress:'10.0.0.1',commonAddress:2}]}};
  const calls=[];const forwardingClient={draft:async()=>structuredClone(draft),sourcePage:async options=>{calls.push(options);return {revisionRowVersion:'4',pageNumber:1,totalPages:1,totalCount:2,points:structuredClone(sourcePoints)};}};
  const args={targetId:'d1',revisionId:'r1',revisionRowVersion:'4',configurationRowVersion:'2',contentSha256:'a'.repeat(64),forwardingClient,setupClient:{read:async()=>structuredClone(setup)}};
  const result=await readDraftForwardingPointTable(args);
  assert.match(result.content,/"开关","单点遥信","","通道","10\.0\.0\.1","2","8","1","上送"/);
  assert.match(result.content,/"计算值","遥测","℃","中心计算"/);assert.match(result.content,/"未知"/);
  assert.deepEqual(calls[0].selectedPointIds,['p1','p2']);assert.equal(calls[0].acquiredOnly,false);
  await assert.rejects(readDraftForwardingPointTable({...args,setupClient:{read:async()=>({...setup,revisionRowVersion:'5'})}}),/采集草稿已变化/);
  let reads=0;await assert.rejects(readDraftForwardingPointTable({...args,forwardingClient:{...forwardingClient,draft:async()=>({...structuredClone(draft),contentSha256:++reads===1?draft.contentSha256:'b'.repeat(64)})}}),/转发草稿已变化/);
  await assert.rejects(readDraftForwardingPointTable({...args,forwardingClient:{...forwardingClient,sourcePage:async()=>({revisionRowVersion:'4',pageNumber:1,totalPages:1,totalCount:1,points:[sourcePoints[0]]})}}),/部分转发来源/);
  const ambiguous=structuredClone(sourcePoints);ambiguous[0].inputs.push({...ambiguous[0].inputs[0],channelId:'c2'});
  await assert.rejects(readDraftForwardingPointTable({...args,forwardingClient:{...forwardingClient,sourcePage:async()=>({revisionRowVersion:'4',pageNumber:1,totalPages:1,totalCount:2,points:ambiguous})}}),/来源不唯一/);
  await assert.rejects(readDraftForwardingPointTable({...args,setupClient:{read:async()=>({...setup,generationInputCurrent:false})}}),/未生成当前点表/);
});

test('平台区间导出只展开实际来源点，保留地址空洞并拒绝不完整来源',async()=>{
  const range={rangeId:'range1',destinationId:'d1',sourceChannelId:'c1',sourceTypeId:1,firstInputIoa:1,lastInputIoa:5,firstOutputIoa:101,outputTypeId:1,enabled:true};
  const draft={revisionId:'r',revisionRowVersion:'4',configurationRowVersion:'2',contentSha256:'a'.repeat(64),configuration:{destinations:[{destinationId:'d1',name:'上送',nodeId:'n1',protocol:'iec104Server',enabled:true,iec104Server:{listenAddress:'0.0.0.0',port:2404,commonAddress:1}}],iec104Ranges:[range],mappings:[]}};
  const point=(id,ioa)=>({id,name:id,type:'single_point',unit:'',inputs:[{channelId:'c1',nodeId:'n1',enabled:true,ioa,typeId:1}]});
  const rows=[point('p1',1),point('p3',3),point('p9',9)];
  const response=points=>({revisionRowVersion:'4',pageNumber:1,totalPages:1,totalCount:points.length,points});
  const forwardingClient={draft:async()=>structuredClone(draft),sourcePage:async options=>{assert.equal(options.channelId,'c1');assert.equal(options.nodeId,'n1');return response(rows);}};
  const setupClient={read:async()=>({revisionRowVersion:'4',setupRowVersion:'3',generationInputCurrent:true,setup:{sources:[{channelId:'c1',nodeId:'n1',name:'通道',remoteAddress:'10.0.0.1',commonAddress:2}]}})};
  const args={targetId:'d1',revisionId:'r',revisionRowVersion:'4',configurationRowVersion:'2',contentSha256:'a'.repeat(64),forwardingClient,setupClient};
  const result=await readDraftForwardingPointTable(args);
  assert.equal(result.content.split('\r\n').length,3);assert.match(result.content,/"p1".*"101"/);assert.match(result.content,/"p3".*"103"/);assert.doesNotMatch(result.content,/"p9"/);
  await assert.rejects(readDraftForwardingPointTable({...args,forwardingClient:{...forwardingClient,sourcePage:async()=>response([])}}),/没有匹配采集点/);
  const bad=point('p2',2);bad.inputs.push({...bad.inputs[0],nodeId:'n2'});
  await assert.rejects(readDraftForwardingPointTable({...args,forwardingClient:{...forwardingClient,sourcePage:async()=>response([bad])}}),/来源不唯一/);
  await assert.rejects(readDraftForwardingPointTable({...args,forwardingClient:{...forwardingClient,sourcePage:async()=>({...response(rows),revisionRowVersion:'5'})}}),/来源点表已变化/);
});

test('平台转发导出按固定版本分批读取，避免重复下载完整来源目录',async()=>{
  const mappings=Array.from({length:101},(_,i)=>({mappingId:`m${i}`,destinationId:'d1',sourcePointId:`p${i}`,expectedPointType:'single_point',enabled:true,operation:'direct',scale:1,offset:0,iec104Address:{ioa:i+1,typeId:1}}));
  const draft={revisionId:'r',revisionRowVersion:'4',configurationRowVersion:'2',contentSha256:'a'.repeat(64),configuration:{destinations:[{destinationId:'d1',name:'上送',nodeId:'n1',protocol:'iec104Server',enabled:true,iec104Server:{listenAddress:'0.0.0.0',port:2404,commonAddress:1}}],iec104Ranges:[],mappings}};
  const counts=[];const forwardingClient={draft:async()=>draft,sourcePage:async({revisionRowVersion,selectedPointIds})=>{counts.push(selectedPointIds.length);return {revisionRowVersion,pageNumber:1,totalPages:1,totalCount:selectedPointIds.length,points:selectedPointIds.map((id,i)=>({id,name:id,type:'single_point',unit:'',inputs:[{channelId:'c1',nodeId:'n1',enabled:true,ioa:i+1,typeId:1}]}))};}};
  const result=await readDraftForwardingPointTable({targetId:'d1',revisionId:'r',revisionRowVersion:'4',configurationRowVersion:'2',contentSha256:'a'.repeat(64),forwardingClient,setupClient:{read:async()=>({revisionRowVersion:'4',setupRowVersion:'3',generationInputCurrent:true,setup:{sources:[{channelId:'c1',nodeId:'n1',name:'通道'}]}})}});
  assert.deepEqual(counts,[100,1]);assert.equal(result.content.split('\r\n').length,102);
});
