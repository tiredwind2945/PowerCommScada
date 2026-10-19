import test from 'node:test';
import assert from 'node:assert/strict';
import {defaultEventComparison,loadEquipmentEventComparison} from '../features/auxiliary/equipment-event-comparison.mjs';
import {equipmentEventChoices,eventCursor,eventRoleLabel} from '../features/auxiliary/equipment-events.mjs';
import {createMonitoring} from '../features/auxiliary/monitoring.mjs';
import {createDataClient} from '../features/data/client.mjs';
const range={from:{seconds:'100',nanos:0},through:{seconds:'200',nanos:0}};
function fixture(count=4){
 const roles=['fire','fault','started','feedback'].slice(0,count),device={equipmentId:'device',slots:roles.map(id=>({slotId:id,name:id,unit:'',allowedPointTypes:['single_point']})),pointBindings:roles.map(id=>({slotId:id,pointId:id+'-point'})),auxiliaryMonitoring:{...createMonitoring('fireController'),signals:roles.map(id=>({role:id,slotId:id,activeValue:id!=='fire'}))}};
 const choices=equipmentEventChoices(device),metadata=choices.map(choice=>({pointId:choice.pointId,name:choice.label,unit:'',valueKind:'single_point',metadataRevisionId:'r',metadataUnavailable:false,sourceStatus:'active',sources:[{nodeId:'n',channelId:'c',bindingId:choice.pointId+'-source',enabled:true}],canReadRealtime:false,canReadHistory:true,historySources:['events']}));
 const sample=(pointId,i=0)=>({projectId:'p',nodeId:'n',streamId:'stream-'+pointId,event:{eventId:pointId+'-event-'+i,eventKind:'pointTransition',pointId,bindingId:pointId+'-source',channelId:'c',sourceGeneration:'18446744073709551615',sequence:String(9007199254740992n+BigInt(i)),sourceEventId:'native-'+i,sourceSequence:'18446744073709551615',effectiveConfigRevision:'r',origin:'live',value:{kind:'singlePoint',value:false},quality:{validity:'good',freshness:'fresh',test:false,substituted:false,raw:{protocol:'iec104',bits:'18446744073709551615'}},sourceTime:null,receivedTime:{seconds:'110',nanos:123}}});
 const page=(pointId,samples=[sample(pointId)])=>({schemaVersion:1,projectId:'p',pointId,from:range.from,through:range.through,samples,truncated:false,nextAfter:null});
 const catalog=pointId=>({schemaVersion:1,purpose:'history',projectId:'p',activeRevisionId:'r',points:metadata.filter(point=>point.pointId===pointId),nextAfterPointId:null});
 const client={points:async fields=>catalog(fields.exactPointId),history:async pointId=>page(pointId)};
 return {device,choices,metadata,sample,page,catalog,client,args:{projectId:'p',revisionId:'r',choices,range}};
}

test('fire comparison defaults include explicit fire/start/feedback/fault, independent of names',()=>{
 const {choices}=fixture();assert.deepEqual(defaultEventComparison(choices),['fire','started','feedback','fault']);
 assert.deepEqual(defaultEventComparison([]),[]);assert.equal(defaultEventComparison([...choices,...choices]).length,4);
});
test('comparison validates selection before requesting and stays inside four roles',async()=>{
 const {args}=fixture();let calls=0;const client={points:async()=>{calls++;}};
 for(const choices of [[],Array(5).fill(args.choices[0]),[args.choices[0],args.choices[0]],[{...args.choices[0],pointId:'bad space'}]])await assert.rejects(loadEquipmentEventComparison(client,{...args,choices}),error=>error.status===400);
 assert.equal(calls,0);
});
test('all catalog checks precede all bounded reads and all postchecks follow all reads',async()=>{
 const f=fixture(),calls=[];
 const client={points:async fields=>{calls.push('catalog:'+fields.exactPointId);return f.catalog(fields.exactPointId);},history:async(pointId,source,receivedRange,after,signal,limit)=>{calls.push('history:'+pointId);assert.equal(source,'events');assert.equal(after,null);assert.deepEqual(receivedRange,range);assert.equal(limit,25);assert.equal(signal.aborted,false);return f.page(pointId);}};
 const result=await loadEquipmentEventComparison(client,f.args);assert.equal(result.rows.length,4);assert.equal(result.limitPerPoint,25);
 assert.ok(calls.slice(0,4).every(call=>call.startsWith('catalog:')));assert.ok(calls.slice(4,8).every(call=>call.startsWith('history:')));assert.ok(calls.slice(8).every(call=>call.startsWith('catalog:')));
});
test('same point aliases are read once, retain each role polarity and do not fabricate extra events',async()=>{
 const f=fixture(2);f.args.choices[1]={...f.choices[1],pointId:f.choices[0].pointId};let reads=0;
 const result=await loadEquipmentEventComparison({...f.client,history:async(pointId,source,receivedRange,after,signal,limit)=>{reads++;assert.equal(limit,100);return f.page(pointId);}},f.args);
 assert.equal(reads,1);assert.equal(result.rows.length,1);assert.equal(result.rows[0].choices.length,2);
 const row=result.rows[0];assert.match(eventRoleLabel(row.sample,row.choices[0],'r',row.metadata),/火警/);assert.match(eventRoleLabel(row.sample,row.choices[1],'r',row.metadata),/无故障/);
});
test('same nanosecond uint64 sequences remain exact and source clock/replay provenance are retained',async()=>{
 const f=fixture(2),first=f.sample(f.choices[0].pointId,1),second=f.sample(f.choices[1].pointId,0);
 first.streamId=second.streamId='shared';first.event.sourceTime={seconds:'109',nanos:9000000,precision:'millisecond',trust:'untrusted'};first.event.origin='replay';first.event.value={kind:'uint64',value:'18446744073709551615'};
 const result=await loadEquipmentEventComparison({...f.client,history:async pointId=>f.page(pointId,[pointId===first.event.pointId?first:second])},f.args);
 assert.deepEqual(result.rows.map(row=>row.sample.event.sequence),['9007199254740992','9007199254740993']);
 assert.deepEqual(result.rows[1].sample.event,first.event);assert.equal(result.rows[1].sample.event.value.value,'18446744073709551615');
});
test('cross-point event ID or stream sequence collisions reject the whole comparison',async()=>{
 for(const kind of ['identity','cursor']){
  const f=fixture(2),client={...f.client,history:async pointId=>{const sample=f.sample(pointId);if(kind==='identity')sample.event.eventId='same-event';else sample.streamId='shared';return f.page(pointId,[sample]);}};
  await assert.rejects(loadEquipmentEventComparison(client,f.args),error=>error.status===502&&/冲突/.test(error.message));
 }
});
test('per-point truncation remains explicit; each original tail is preserved without a global cursor',async()=>{
 const f=fixture(2),result=await loadEquipmentEventComparison({...f.client,history:async pointId=>{const page=f.page(pointId);if(pointId===f.choices[0].pointId){page.truncated=true;page.nextAfter=eventCursor(page.samples[0]);}return page;}},f.args);
 assert.equal(result.truncated,true);assert.equal(result.coverage[0].truncated,true);assert.deepEqual(result.coverage[0].nextAfter,eventCursor(f.sample(f.choices[0].pointId)));
 assert.equal(result.coverage[1].truncated,false);assert.equal(result.nextAfter,undefined);
});
test('total budget is 100 across four points and per-point overflow is rejected rather than cut',async()=>{
 const f=fixture();const client={...f.client,history:async(pointId,source,receivedRange,after,signal,limit)=>f.page(pointId,Array.from({length:limit},(_,i)=>f.sample(pointId,i)))};
 assert.equal((await loadEquipmentEventComparison(client,f.args)).rows.length,100);
 await assert.rejects(loadEquipmentEventComparison({...client,history:async pointId=>f.page(pointId,Array.from({length:26},(_,i)=>f.sample(pointId,i)))},f.args),error=>error.status===502);
});
test('missing event policy refuses the batch before any history requests',async()=>{
 const f=fixture(),client={...f.client,points:async fields=>{const body=structuredClone(f.catalog(fields.exactPointId));if(fields.exactPointId===f.choices[0].pointId)body.points[0].historySources=['realtime'];return body;},history:async()=>{throw Error('should not read');}};
 await assert.rejects(loadEquipmentEventComparison(client,f.args),error=>error.status===409&&/events/.test(error.message));
});
test('before or after permission loss and revision or metadata change cannot return partial results',async()=>{
 for(const mode of ['before','after','revision','metadata','type','unit']){
  const f=fixture(),reads=new Map(),client={...f.client,points:async fields=>{
   const count=(reads.get(fields.exactPointId)||0)+1;reads.set(fields.exactPointId,count);
   if(fields.exactPointId!==f.choices[0].pointId)return f.catalog(fields.exactPointId);
   if(mode==='before'||mode==='after'&&count===2)throw Object.assign(Error('withdrawn'),{status:403});
   const body=structuredClone(f.catalog(fields.exactPointId));if(mode==='revision')body.activeRevisionId='new';if(mode==='metadata'&&count===2)body.points[0].name='changed';if(mode==='type')body.points[0].valueKind='text';if(mode==='unit')body.points[0].unit='V';return body;
  }};
  await assert.rejects(loadEquipmentEventComparison(client,f.args),error=>[403,409].includes(error.status));
 }
});
test('one failed request aborts sibling reads and does not resolve with earlier results',async()=>{
 const f=fixture(),aborted=[];
 const client={...f.client,history:async(pointId,source,receivedRange,after,signal)=>{
  if(pointId===f.choices[0].pointId)throw Object.assign(Error('denied'),{status:403});
  return new Promise((resolve,reject)=>signal.addEventListener('abort',()=>{aborted.push(pointId);reject(new DOMException('aborted','AbortError'));},{once:true}));
 }};
 await assert.rejects(loadEquipmentEventComparison(client,f.args),error=>error.status===403);assert.equal(aborted.length,3);
});
test('parent cancellation prevents late metadata or history from publishing a result',async()=>{
 const f=fixture(1),controller=new AbortController();controller.abort();await assert.rejects(loadEquipmentEventComparison(f.client,f.args,controller.signal),{name:'AbortError'});
 const later=new AbortController(),client={...f.client,history:async pointId=>{later.abort();return f.page(pointId);}};
 await assert.rejects(loadEquipmentEventComparison(client,f.args,later.signal),{name:'AbortError'});
});
test('empty stored windows stay empty and historical revisions or bad quality keep original semantics',async()=>{
 const f=fixture(2),result=await loadEquipmentEventComparison({...f.client,history:async pointId=>f.page(pointId,[])},f.args);assert.deepEqual(result.rows,[]);assert.ok(result.coverage.every(item=>item.count===0&&!item.truncated));
 for(const patch of [{effectiveConfigRevision:'old'},{quality:{...f.sample(f.choices[0].pointId).event.quality,validity:'bad'}}]){
  const sample=f.sample(f.choices[0].pointId);Object.assign(sample.event,patch);assert.match(eventRoleLabel(sample,f.choices[0],'r',f.metadata[0]),/仅展示原值/);
 }
});
test('HTTP client sends the bounded event limit and rejects an oversized response',async()=>{
 const f=fixture(),limits=[];
 const fetcher=async url=>{const u=new URL(url,'http://local'),pointId=u.searchParams.get('exactPointId')||u.searchParams.get('pointId');if(u.pathname.endsWith('/points'))return new Response(JSON.stringify(f.catalog(pointId)));limits.push(u.searchParams.get('limit'));return new Response(JSON.stringify(f.page(pointId)));};
 const result=await loadEquipmentEventComparison(createDataClient({projectId:'p',purpose:'history'},fetcher),f.args);assert.equal(result.rows.length,4);assert.deepEqual(limits,['25','25','25','25']);
 let requests=0;const client=createDataClient({projectId:'p'},async()=>{requests++;return new Response(JSON.stringify(f.page(f.choices[0].pointId,[f.sample(f.choices[0].pointId),f.sample(f.choices[0].pointId,1)])));});
 await assert.rejects(client.history(f.choices[0].pointId,'events',range,null,undefined,1),error=>error.status===502);
 for(const limit of [0,101,1.5,'25'])await assert.rejects(client.history('x','events',range,null,undefined,limit),error=>error.status===400);assert.equal(requests,1);
});
