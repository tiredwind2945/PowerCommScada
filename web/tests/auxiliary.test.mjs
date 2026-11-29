import test from 'node:test';
import assert from 'node:assert/strict';
import {moduleFor,modulesFor,slotRows,visiblePointIds,slotReading,resolveVisiblePoints,scopedAlarms} from '../features/auxiliary/model.mjs';
const device={equipmentId:'d',category:'environment',name:'烟感名称也不改变类别',slots:[{slotId:'temperature',name:'温度',unit:'C'}],pointBindings:[{slotId:'temperature',pointId:'p'}]};
const metadata=id=>({pointId:id,name:id,unit:'C',valueKind:'analog',metadataRevisionId:'r',metadataUnavailable:false,sourceStatus:'active',sources:[{nodeId:'n',channelId:'c',bindingId:'b',enabled:true}],canReadRealtime:true,canReadHistory:true,historySources:[]});
const state={configRevision:'r',availability:'current',point:{value:{kind:'uint64',value:'18446744073709551615'},quality:{validity:'good',freshness:'fresh',test:false,substituted:false}}};
test('published categories assemble only applicable modules; unknown categories remain visible without name guessing',()=>{
  assert.equal(moduleFor(device),'environment');assert.equal(moduleFor({...device,category:'vendor_smoke'}),'general');
  assert.deepEqual(modulesFor([device,{...device,category:'lighting'}]).map(item=>item.id),['environment','lighting']);
  assert.deepEqual(modulesFor([]),[]);
  assert.equal(moduleFor({...device,category:'monitoring'}),'monitoring');
});
test('slots reuse stable point identities and the visible read set has a 32 point bound',()=>{
  const rows=slotRows(device);assert.equal(rows[0].pointId,'p');
  assert.deepEqual(visiblePointIds([...rows,...rows,{pointId:''}]),['p']);
  assert.equal(visiblePointIds(Array.from({length:70},(_,i)=>({pointId:'p'+i}))).length,32);
});
test('exact values, stale snapshots, revoked reads and draft preview never fabricate a healthy device',()=>{
  const row=slotRows(device)[0],readings={'["n","p"]':{state,confirmed:true}};
  assert.equal(slotReading(row,[metadata('p')],readings).value,'18446744073709551615');
  assert.equal(slotReading(row,[metadata('p')],readings).status,'当前有效');
  assert.equal(slotReading(row,[metadata('p')],{'["n","p"]':{state,confirmed:false}}).tone,'unknown');
  assert.match(slotReading(row,[{...metadata('p'),metadataRevisionId:'next'}],readings).status,/旧版本/);
  assert.equal(slotReading(row,[{...metadata('p'),canReadRealtime:false}],readings).value,'—');
  assert.equal(slotReading(row,[],readings).value,'—');
  assert.equal(slotReading(row,[metadata('p')],readings,true).value,'—');
  assert.equal(slotReading({...row,pointId:''},[],{}).status,'待绑定');
});
test('visible metadata is resolved only through the granted catalog with bounded concurrency and published revision checks',async()=>{
  let current=0,maximum=0;const ids=Array.from({length:12},(_,i)=>'p'+i),calls=[];
  const fetcher=async url=>{const fields=new URL(url,'http://localhost').searchParams;calls.push(fields);maximum=Math.max(maximum,++current);await new Promise(resolve=>setTimeout(resolve,1));current--;return new Response(JSON.stringify({schemaVersion:1,purpose:'realtime',projectId:'project',activeRevisionId:'r',points:[metadata(fields.get('exactPointId'))],nextAfterPointId:null}));};
  const result=await resolveVisiblePoints('project','r',ids,new AbortController().signal,fetcher);
  assert.equal(result.length,12);assert.ok(maximum<=4);assert.ok(calls.every(query=>query.get('projectId')==='project'&&query.get('limit')==='1'));
  await assert.rejects(resolveVisiblePoints('project','new',ids.slice(0,1),new AbortController().signal,fetcher),{status:502});
  await assert.rejects(resolveVisiblePoints('project','r',Array.from({length:2001},(_,i)=>'p'+i),null,fetcher),/2000/);
  await assert.rejects(resolveVisiblePoints('project','r',['p0'],null,async()=>new Response(JSON.stringify({code:'DENIED',message:'denied'}),{status:403})),{status:403});
});
test('large view resolves 581 authorized points with two revision-bound catalog pages',async()=>{
  const ids=Array.from({length:581},(_,i)=>'p'+i).sort(),calls=[];
  const fetcher=async url=>{const q=new URL(url,'http://localhost').searchParams;calls.push(q);const start=q.has('afterPointId')?ids.indexOf(q.get('afterPointId'))+1:0,limit=Number(q.get('limit')),rows=ids.slice(start,start+limit);return new Response(JSON.stringify({schemaVersion:1,purpose:'realtime',projectId:'project',activeRevisionId:'r',points:rows.map(metadata),nextAfterPointId:start+limit<ids.length?rows.at(-1):null}));};
  const result=await resolveVisiblePoints('project','r',ids,new AbortController().signal,fetcher);assert.deepEqual(result.map(p=>p.pointId),ids);assert.equal(calls.length,2);assert.ok(calls.every(q=>q.get('limit')==='400'&&q.get('expectedActiveRevisionId')==='r'&&!q.has('exactPointId')));
  await assert.rejects(resolveVisiblePoints('project','new',ids,new AbortController().signal,fetcher),{status:502});
});
test('alarm summaries use authorized server rule states scoped by actual device bindings',()=>{
  const records=[{rule:{pointId:'p'},state:{active:true}},{rule:{pointId:'foreign'},state:{active:true}},{rule:{pointId:'p'},state:{active:false,occurrenceId:'old',acknowledged:false}},{rule:{pointId:'p'},state:{active:false,occurrenceId:'old',acknowledged:true}}];
  assert.deepEqual(scopedAlarms(records,[device]),[records[0],records[2]]);
});
