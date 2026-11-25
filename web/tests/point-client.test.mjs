import test from 'node:test';
import assert from 'node:assert/strict';
import {createScadaPointClient} from '../features/points/scada-client.mjs';
const policy={schemaVersion:1,onValueChange:true,onQualityChange:true,periodicMillis:5000,maximumGapMillis:12000,floatDeadband:0,inputSource:'events'};
const input={bindingId:'binding-1',channelId:'channel-a',ioa:1,typeId:1,enabled:false};
const point={pointId:'point-a',type:'single_point',name:'开关位置',unit:'',iec104Inputs:[input],historyPolicy:policy,rowVersion:'9007199254740993'};
const page={schemaVersion:'1',projectId:'project-1',revisionId:'draft-1',revisionRowVersion:'9007199254740995',points:[point],nextAfterPointId:null};
const json=(value,status=200)=>new Response(JSON.stringify(value),{status});
test('delete sends both exact versions, verifies the receipt, and never replays an unknown result',async()=>{
  const calls=[];const receipt={schemaVersion:'1',projectId:'project-1',revisionId:'draft-1',pointId:'point-a',deleted:true,revisionRowVersion:'9007199254740996'};
  const client=createScadaPointClient({projectId:'project-1',csrfToken:'csrf'},async(url,options)=>{calls.push({url,options});return json(receipt)});
  await client.remove('draft-1',page.revisionRowVersion,{id:point.pointId,rowVersion:point.rowVersion});
  assert.equal(calls[0].options.method,'DELETE');assert.equal(calls[0].options.headers['X-CSRF-Token'],'csrf');
  assert.deepEqual(JSON.parse(calls[0].options.body),{schemaVersion:'1',projectId:'project-1',revisionId:'draft-1',pointId:'point-a',expectedRevisionRowVersion:page.revisionRowVersion,expectedPointRowVersion:point.rowVersion});
  for(const invalid of [{...receipt,pointId:'other'},{...receipt,deleted:false},{...receipt,revisionRowVersion:'9007199254740997'}]){
    const other=createScadaPointClient({projectId:'project-1'},async()=>json(invalid));await assert.rejects(other.remove('draft-1',page.revisionRowVersion,{id:point.pointId,rowVersion:point.rowVersion}),{status:502});
  }
  let attempts=0;const lost=createScadaPointClient({projectId:'project-1'},async()=>{attempts++;throw Error('lost')});
  await assert.rejects(lost.remove('draft-1','1',{id:'point-a',rowVersion:'1'}),{status:0});assert.equal(attempts,1);
});
test('list preserves type, disabled bindings, all history fields and large versions',async()=>{
  let call;
  const client=createScadaPointClient({projectId:'project-1'},async(url,options)=>{call={url,options};return json(page)});
  const result=await client.list('draft-1',{channelId:'channel-a'});
  const query=new URL(call.url,'http://localhost').searchParams;
  assert.equal(query.get('projectId'),'project-1');assert.equal(query.get('channelId'),'channel-a');assert.equal(query.get('limit'),'50');
  assert.equal(result.revisionRowVersion,page.revisionRowVersion);assert.equal(result.points[0].rowVersion,point.rowVersion);
  assert.deepEqual(result.points[0].historyPolicy,policy);assert.deepEqual(result.points[0].inputs,[input]);
});
test('list sends a literal full-catalog search with the channel and cursor',async()=>{
  let url;const client=createScadaPointClient({projectId:'project-1'},async(value)=>{url=value;return json(page)});
  await client.list('draft-1',{channelId:'channel-a',text:' 开关%_ '});
  const query=new URL(url,'http://localhost').searchParams;
  assert.equal(query.get('text'),'开关%_');assert.equal(query.get('channelId'),'channel-a');
  await assert.rejects(client.list('draft-1',{text:'\u0000'}),{status:400});
  await assert.rejects(client.list('draft-1',{text:'a'.repeat(129)}),{status:400});
});
test('update can detach inputs without losing identity, type or historical policy',async()=>{
  let call;
  const client=createScadaPointClient({projectId:'project-1',csrfToken:'csrf'},async(url,options)=>{call={url,options};return json({...point,schemaVersion:'1',projectId:'project-1',revisionId:'draft-1',iec104Inputs:[]})});
  await client.save('draft-1',page.revisionRowVersion,{id:point.pointId,type:point.type,name:point.name,unit:point.unit,inputs:[],historyPolicy:policy,rowVersion:point.rowVersion},true);
  const body=JSON.parse(call.options.body);
  assert.equal(call.options.method,'PUT');assert.equal(call.options.headers['X-CSRF-Token'],'csrf');
  assert.equal(body.expectedPointRowVersion,point.rowVersion);assert.equal(body.expectedRevisionRowVersion,page.revisionRowVersion);
  assert.deepEqual(body.iec104Inputs,[]);assert.deepEqual(body.historyPolicy,policy);assert.equal(body.pointId,point.pointId);assert.equal(body.type,point.type);
  assert.equal(Object.hasOwn(body,'approved'),false);
});
test('rejects wrong scope, incompatible semantics and broken pagination',async()=>{
  for(const invalid of [{...page,projectId:'other'},{...page,points:[point,point]},{...page,nextAfterPointId:'other'},{...page,revisionRowVersion:3},{...page,points:[{...point,iec104Inputs:[{...input,typeId:13}]}]},{...page,revisionRowVersion:'18446744073709551616'}]) {
    const client=createScadaPointClient({projectId:'project-1'},async()=>json(invalid));
    await assert.rejects(client.list('draft-1'),{status:502});
  }
  const client=createScadaPointClient({projectId:'project-1'},async()=>json(page));
  await assert.rejects(client.list('draft-1',{channelId:'different'}),{status:502});
});
test('current authorization errors and conflicts are preserved',async()=>{
  for(const status of [401,403,409]) {
    const client=createScadaPointClient({projectId:'project-1'},async()=>json({code:'DRAFT_POINT_CONFLICT',message:'草稿已变化'},status));
    await assert.rejects(client.list('draft-1'),{status,code:'DRAFT_POINT_CONFLICT',message:'草稿已变化'});
  }
});
test('an aborted write is unknown and is never automatically retried',async()=>{
  const controller=new AbortController();let calls=0;
  const client=createScadaPointClient({projectId:'project-1'},async(_url,options)=>{
    calls++;controller.abort();assert.equal(options.signal.aborted,true);throw new Error('response lost');
  });
  await assert.rejects(client.save('draft-1','1',{id:point.pointId,type:point.type,name:point.name,unit:'',inputs:[input],historyPolicy:null},false,controller.signal),{status:0});
  assert.equal(calls,1);
});

test('new MMS point signals advanced binding ownership while an ordinary detached edit retains original shape',async()=>{
  let sent;const reply={...point,iec104Inputs:[],schemaVersion:'1',projectId:'project-1',revisionId:'draft-1'};
  const client=createScadaPointClient({projectId:'project-1',csrfToken:'csrf'},async(_url,options)=>{sent=JSON.parse(options.body);return json(reply)});
  const value={id:point.pointId,type:'single_point',name:point.name,unit:'',inputs:[],historyPolicy:policy,inputProtocol:'iec61850',rowVersion:point.rowVersion};
  await client.save('draft-1',page.revisionRowVersion,value,false);
  assert.equal(sent.inputProtocol,'iec61850');assert.deepEqual(sent.iec104Inputs,[]);assert.deepEqual(sent.historyPolicy,policy);
  await client.save('draft-1',page.revisionRowVersion,value,true);assert.equal(Object.hasOwn(sent,'inputProtocol'),false);assert.equal(sent.expectedPointRowVersion,point.rowVersion);
});

test('new unbound point has explicit non-protocol intent and keeps the ordinary update shape',async()=>{
  let sent;const reply={...point,iec104Inputs:[],schemaVersion:'1',projectId:'project-1',revisionId:'draft-1'};
  const client=createScadaPointClient({projectId:'project-1',csrfToken:'csrf'},async(_url,options)=>{sent=JSON.parse(options.body);return json(reply)});
  const value={id:point.pointId,type:'single_point',name:point.name,unit:'',inputs:[],historyPolicy:policy,sourceKind:'unbound',rowVersion:point.rowVersion};
  await client.save('draft-1',page.revisionRowVersion,value,false);assert.equal(sent.sourceKind,'unbound');assert.equal(Object.hasOwn(sent,'inputProtocol'),false);assert.deepEqual(sent.iec104Inputs,[]);assert.deepEqual(sent.historyPolicy,policy);
  await client.save('draft-1',page.revisionRowVersion,value,true);assert.equal(Object.hasOwn(sent,'sourceKind'),false);assert.equal(sent.expectedPointRowVersion,point.rowVersion);
  for(const invalid of [{...value,sourceKind:'calculated'},{...value,inputProtocol:'iec61850'},{...value,inputs:[input]},{...value,type:'double_point'}])await assert.rejects(client.save('draft-1','1',invalid,false),{status:400});
});

test('unknown unbound creation is checked by the original point ID without replaying POST',async()=>{
  const calls=[];const reply={...point,iec104Inputs:[],historyPolicy:null,schemaVersion:'1',projectId:'project-1',revisionId:'draft-1'};
  const client=createScadaPointClient({projectId:'project-1'},async(url,options)=>{calls.push({url,method:options.method||'GET'});if(options.method==='POST')throw new Error('lost response');return json(reply);});
  const value={id:point.pointId,type:'single_point',name:point.name,unit:'',inputs:[],historyPolicy:null,sourceKind:'unbound'};
  await assert.rejects(client.save('draft-1','1',value,false),{status:0});assert.equal(calls.length,1);
  const actual=await client.get('draft-1',value.id);assert.equal(actual.id,value.id);assert.deepEqual(calls.map(call=>call.method),['POST','GET']);
  const query=new URL(calls[1].url,'http://localhost').searchParams;assert.equal(query.get('projectId'),'project-1');assert.equal(query.get('revisionId'),'draft-1');assert.equal(query.get('pointId'),value.id);
  const wrong=createScadaPointClient({projectId:'project-1'},async()=>json({...reply,pointId:'other'}));await assert.rejects(wrong.get('draft-1',value.id),{status:502});
});

test('编辑点位时保留状态含义，明确清除时发送 null；旧服务缺字段不伪造',async()=>{
 const mapping={schemaVersion:1,falseText:'未断线',trueText:'断线'};
 let sent;const client=createScadaPointClient({projectId:'project-1'},async(_url,options)=>{
  if(options.method==='PUT'){sent=JSON.parse(options.body);return json({...point,stateSemantics:sent.stateSemantics,schemaVersion:'1',projectId:'project-1',revisionId:'draft-1'});}
  return json({...page,points:[{...point,stateSemantics:mapping}]});
 });
 const listed=await client.list('draft-1');assert.deepEqual(listed.points[0].stateSemantics,mapping);
 await client.save('draft-1',page.revisionRowVersion,{...listed.points[0],unit:'V'},true);assert.deepEqual(sent.stateSemantics,mapping);
 await client.save('draft-1',page.revisionRowVersion,{...listed.points[0],stateSemantics:null},true);assert.equal(sent.stateSemantics,null);
 const old=await createScadaPointClient({projectId:'project-1'},async()=>json(page)).list('draft-1');
 assert.equal(Object.hasOwn(old.points[0],'stateSemantics'),false);
});

test('服务端未回显请求的状态含义时不报告保存成功',async()=>{
 const mapping={schemaVersion:1,falseText:'正常',trueText:'告警'};
 const client=createScadaPointClient({projectId:'project-1'},async()=>json({...point,schemaVersion:'1',projectId:'project-1',revisionId:'draft-1'}));
 await assert.rejects(client.save('draft-1',page.revisionRowVersion,{id:point.pointId,type:point.type,name:point.name,unit:point.unit,inputs:[input],historyPolicy:policy,rowVersion:point.rowVersion,stateSemantics:mapping},true),{status:502});
});

test('numbered pages bind search/channel/version and validate total, range, predecessor and last-page receipts',async()=>{
 let query;
 const rows=Array.from({length:22},(_,i)=>({...point,pointId:`p-${String(100+i).padStart(3,'0')}`}));
 const numbered={...page,points:rows,pageNumber:3,pageSize:50,totalCount:122,totalPages:3,afterPointId:'p-099'};
 const client=createScadaPointClient({projectId:'project-1'},async url=>{query=new URL(url,'http://localhost').searchParams;return json(numbered);});
 const actual=await client.page('draft-1',{pageNumber:'last',channelId:'channel-a',text:'%_开关',expectedRevisionRowVersion:page.revisionRowVersion});
 assert.equal(query.get('page'),'last');assert.equal(query.get('limit'),'50');assert.equal(query.get('afterPointId'),null);assert.equal(query.get('expectedRevisionRowVersion'),page.revisionRowVersion);assert.equal(query.get('channelId'),'channel-a');assert.equal(query.get('text'),'%_开关');
 assert.equal(actual.totalCount,122);assert.equal(actual.pageNumber,3);assert.equal(actual.afterPointId,'p-099');assert.equal(actual.points.length,22);
 for(const bad of [{...numbered,totalCount:123},{...numbered,pageNumber:2},{...numbered,pageSize:100},{...numbered,totalPages:4},{...numbered,afterPointId:null},{...numbered,afterPointId:'z-after'},{...numbered,nextAfterPointId:'p-121'},{...numbered,revisionRowVersion:'1'}]){
   const other=createScadaPointClient({projectId:'project-1'},async()=>json(bad));
   await assert.rejects(other.page('draft-1',{pageNumber:'last',expectedRevisionRowVersion:page.revisionRowVersion}),{status:502});
 }
 const clamped=await client.page('draft-1',{pageNumber:999});assert.equal(clamped.pageNumber,3);
});
test('empty numbered pages remain one navigable range and invalid requests issue no calls',async()=>{
 let calls=0;
 const empty={...page,points:[],pageNumber:1,pageSize:20,totalCount:0,totalPages:1,afterPointId:null};
 const client=createScadaPointClient({projectId:'project-1'},async()=>{calls++;return json(empty);});
 const result=await client.page('draft-1',{pageNumber:'last',pageSize:20});assert.equal(result.totalCount,0);assert.equal(result.afterPointId,'');assert.equal(result.totalPages,1);
 const before=calls;
 for(const options of [{afterPointId:'point-a'},{pageNumber:0},{pageNumber:'2'},{pageNumber:1.5},{pageNumber:2147483648},{pageSize:0},{pageSize:101},{expectedRevisionRowVersion:'01'}])await assert.rejects(client.page('draft-1',options),{status:400});
 assert.equal(calls,before);
});
test('large acquisition catalogs request and retain only the requested last page',async()=>{
 for(const total of [168744,200000]){
  const size=50,pages=Math.ceil(total/size),first=(pages-1)*size;
  const rows=Array.from({length:total-first},(_,i)=>({...point,pointId:`p-${String(first+i).padStart(6,'0')}`}));
  const body={...page,points:rows,pageNumber:pages,pageSize:size,totalCount:total,totalPages:pages,afterPointId:`p-${String(first-1).padStart(6,'0')}`};
  const calls=[];const client=createScadaPointClient({projectId:'project-1'},async url=>{calls.push(new URL(url,'http://localhost'));return json(body);});
  const result=await client.page('draft-1',{pageNumber:'last',pageSize:size,expectedRevisionRowVersion:page.revisionRowVersion});
  assert.equal(calls.length,1);assert.equal(calls[0].searchParams.get('limit'),'50');assert.equal(result.totalCount,total);assert.equal(result.points.length,total-first);assert.equal(result.points.at(-1).id,`p-${String(total-1).padStart(6,'0')}`);
 }
});


test('平台参考插入绑定参考点版本且仅发送一次创建',async()=>{
 let body,calls=0;const client=createScadaPointClient({projectId:'project-1'},async(url,options)=>{calls++;body=JSON.parse(options.body);return json({...point,schemaVersion:'1',projectId:'project-1',revisionId:'draft-1',rowVersion:'1'});});
 await client.save('draft-1','8',{id:'point-a',type:point.type,name:point.name,unit:point.unit,inputs:[input],historyPolicy:null},false,undefined,{id:'reference',rowVersion:'7'});
 assert.equal(body.referencePointId,'reference');assert.equal(body.expectedReferenceRowVersion,'7');assert.equal(calls,1);
});

test('点维护类型筛选绑定编号分页并拒绝返回错误类型',async()=>{
 let url;const numbered={...page,pageNumber:1,pageSize:50,totalCount:1,totalPages:1,afterPointId:null};
 const client=createScadaPointClient({projectId:'project-1'},async value=>{url=value;return json(numbered);});
 const result=await client.page('draft-1',{kind:'signal'});assert.equal(result.points.length,1);assert.equal(new URL(url,'http://localhost').searchParams.get('kind'),'signal');
 await assert.rejects(client.page('draft-1',{kind:'measurement'}),{status:502});
 await assert.rejects(client.page('draft-1',{kind:'invalid'}),{status:400});
 await assert.rejects(client.list('draft-1',{kind:'signal'}),{status:400});
});
