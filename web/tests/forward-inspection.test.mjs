import test from 'node:test';
import assert from 'node:assert/strict';
import {inspectProject,inspectionIds,classifyInspectionPoint} from '../features/data/inspection.mjs';
import {runtimeFocus} from '../features/forwarding/runtime-focus.mjs';
import {mappingReviewRecords,filterMappingRecords,mappingCsv} from '../features/forwarding/forward-mapping-review.mjs';
const signal=()=>new AbortController().signal;
function fixture(){
  const points=Array.from({length:65},(_,i)=>({pointId:String(i),name:`点 ${i}`,sourceStatus:'active',metadataRevisionId:'r',canReadRealtime:true,sources:[{enabled:true,nodeId:'n',channelId:'c'}]}));
  const sizes=[];
  const client={points:async()=>({activeRevisionId:'r',points:structuredClone(points),nextAfterPointId:null}),pointSet:async refs=>{sizes.push(refs.length);return {points:refs.map(ref=>({...ref,state:{configRevision:'r',availability:'current',point:{quality:{validity:ref.pointId==='64'?'bad':'good',freshness:'fresh'}}}}))};}};
  const runtime={startedAt:0,config:{configuration:{mappings:[]}},result:{nodes:[{nodeId:'n',outputs:[],observation:{status:'current',validForMillis:5000,runtimeStatistics:[{channelId:'c',state:'running'}]}}]}};
  return {points,sizes,client,runtime,args:{client,projectId:'p',revisionId:'r',signal:signal(),now:()=>1000,readRuntime:async()=>runtime}};
}
test('inspection reads all 65 points in bounded batches, including issues outside visible window',async()=>{
  const f=fixture(),r=await inspectProject(f.args);assert.deepEqual(f.sizes,[32,32,1]);assert.equal(r.total,65);assert.equal(r.counts.quality,1);assert.deepEqual([...inspectionIds(r,'issues')],['64']);
});
test('paged inspection rechecks only the requested page and never follows its next cursor',async()=>{
  const f=fixture(),requests=[];f.client.points=async fields=>{requests.push(fields);return {activeRevisionId:'r',points:structuredClone(f.points),nextAfterPointId:'next-page'};};
  const pageFields={afterPointId:'prior-page',channelKey:'channel',q:'signal'};
  const r=await inspectProject({...f.args,pageFields});assert.equal(r.total,65);assert.equal(requests.length,2);
  assert.ok(requests.every(v=>v.afterPointId==='prior-page'&&v.channelKey==='channel'&&v.q==='signal'&&v.limit===100&&v.expectedActiveRevisionId==='r'));
  let reads=0;f.client.points=async()=>({activeRevisionId:'r',points:++reads===1?f.points:f.points.slice(1),nextAfterPointId:'next-page'});
  await assert.rejects(inspectProject({...f.args,pageFields}),/授权范围变化/);
});
test('failed later batch, revoked scope and changed final directory yield no partial result',async()=>{
  const f=fixture();let n=0,original=f.client.pointSet;f.client.pointSet=async(...args)=>{if(++n===2)throw Object.assign(Error('撤权'),{status:403});return original(...args);};await assert.rejects(inspectProject(f.args),/撤权/);
  const g=fixture();n=0;g.client.points=async()=>({activeRevisionId:'r',points:++n===1?g.points:g.points.slice(0,64),nextAfterPointId:null});await assert.rejects(inspectProject(g.args),/授权范围变化/);
  const h=fixture();h.client.points=async()=>({activeRevisionId:'other',points:h.points,nextAfterPointId:null});await assert.rejects(inspectProject(h.args),/版本已变化/);
});
test('unknown or expired observations never assert connection health; cumulative rejects only associate mapped points',async()=>{
  const f=fixture(),node=f.runtime.result.nodes[0];node.observation.status='unknown';let r=await inspectProject(f.args);assert.equal(r.counts.connection,0);assert.equal(r.counts.unchecked,65);
  node.observation.status='current';node.observation.validForMillis=100;node.observation.runtimeStatistics[0].state='error';r=await inspectProject(f.args);assert.equal(r.counts.connection,0);
  node.observation.validForMillis=5000;node.outputs=[{channelId:'out',destinationId:'d'}];node.observation.runtimeStatistics.push({channelId:'out',udp:{rejectedRequests:'3'}});f.runtime.config.configuration.mappings=[{destinationId:'d',sourcePointId:'64',enabled:true},{destinationId:'d',sourcePointId:'0',enabled:false}];r=await inspectProject(f.args);assert.equal(r.counts.connection,65);assert.deepEqual([...inspectionIds(r,'forwarding')],['64']);
});
test('stale, bad quality and inaccessible samples retain separate semantics; abort and time budget stop scanning',async()=>{
  const f=fixture();assert.deepEqual(classifyInspectionPoint(f.points[0],{state:{configRevision:'old',availability:'current',point:{quality:{validity:'good',freshness:'fresh'}}}},{state:'running'},false),['stale']);
  assert.deepEqual(classifyInspectionPoint({...f.points[0],canReadRealtime:false},null,{state:'running'},false),['unchecked']);
  const abort=new AbortController();abort.abort();await assert.rejects(inspectProject({...f.args,signal:abort.signal}),{name:'AbortError'});
  let now=0;await assert.rejects(inspectProject({...f.args,now:()=>now+=46000}),/45 秒/);
});
test('runtime navigation matches exact stable target and refuses changed revisions or replacement targets',()=>{
  const ref={projectId:'p',revisionId:'r',nodeId:'n',channelId:'c',destinationId:'d'},context={projectId:'p',activeRevisionId:'r',destinations:[{destinationId:'d',nodeId:'n'}]};
  assert.equal(runtimeFocus(ref,context).status,'found');assert.equal(runtimeFocus(ref,{...context,activeRevisionId:'new'}).status,'changed');assert.equal(runtimeFocus(ref,{...context,destinations:[{destinationId:'d',nodeId:'other'}]}).status,'missing');assert.equal(runtimeFocus(ref,{...context,projectId:'other'}).status,'none');
});
test('mapping search spans full IOA/index/address, prioritizes problems and changes, CSV remains complete',()=>{
  const d={destinationId:'d',enabled:true,name:'中心',protocol:'udpSender',udpSender:{remoteAddress:'127.0.0.1',remotePort:9300},sendPolicy:{mode:'change'}};
  const p=(id,ioa)=>({id,name:`点${id}`,sourceStatus:'active',inputs:[{channelId:'c',enabled:true,ioa,typeId:13}]});
  const m=(id,index)=>({mappingId:id,sourcePointId:id,destinationId:'d',enabled:true,udpAddress:{monitorIndex:index},operation:'direct',scale:1,offset:0});
  const review={projectId:'p',revisionId:'r',revisionRowVersion:'2',comparisonAvailable:true,points:[p('a',1052),p('b',1053),p('c',1054)],channels:[{id:'c',enabled:true}],configuration:{destinations:[d],mappings:[m('a',52),{...m('b',53),enabled:false}]},published:{configuration:{destinations:[d],mappings:[m('a',51)]}}};
  let records=mappingReviewRecords(review);assert.deepEqual(filterMappingRecords(records,{query:'1052 52'}).map(r=>r.row[1]),['a']);assert.equal(filterMappingRecords(records,{filter:'unmapped'}).length,1);assert.equal(filterMappingRecords(records,{filter:'disabled'}).length,1);assert.equal(filterMappingRecords(records,{filter:'changed'}).length,2);assert.ok(filterMappingRecords(records)[0].flags.length);assert.match(mappingCsv(review),/点c/);
  review.channels[0].enabled=false;assert.equal(filterMappingRecords(mappingReviewRecords(review),{filter:'source'}).length,1);
  review.comparisonAvailable=false;assert.ok(mappingReviewRecords(review).every(r=>r.change==='unknown'));
});

test('mapping search does not match hidden logical IDs',()=>{
 const review={points:[{id:'hidden-1052',name:'点',inputs:[],sourceStatus:'unbound'}],configuration:{mappings:[],destinations:[]}};assert.equal(filterMappingRecords(mappingReviewRecords(review),{query:'1052'}).length,0);
});
