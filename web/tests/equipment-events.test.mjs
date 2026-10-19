import test from 'node:test';
import assert from 'node:assert/strict';
import {equipmentEventChoices,eventCursor,validateEquipmentEventPage,loadEquipmentEvents,eventRoleLabel} from '../features/auxiliary/equipment-events.mjs';
import {createDataClient} from '../features/data/client.mjs';
import {createMonitoring} from '../features/auxiliary/monitoring.mjs';

const range={from:{seconds:'100',nanos:0},through:{seconds:'200',nanos:0}};
const quality={validity:'good',freshness:'fresh',test:false,substituted:false,raw:{protocol:'iec104',bits:'18446744073709551615'}};
const event=(sequence='1',patch={})=>({eventId:`event-${sequence}`,eventKind:'pointTransition',pointId:'point',bindingId:'input',channelId:'channel',sourceGeneration:'18446744073709551615',sequence,sourceEventId:null,sourceSequence:null,effectiveConfigRevision:'revision',origin:'live',value:{kind:'singlePoint',value:false},quality:structuredClone(quality),sourceTime:null,receivedTime:{seconds:'110',nanos:123},...patch});
const sample=(sequence='1',patch={})=>({projectId:'p',nodeId:'node',streamId:'stream',event:event(sequence,patch)});
const page=(samples=[sample()],patch={})=>({schemaVersion:1,projectId:'p',pointId:'point',from:range.from,through:range.through,samples,truncated:false,nextAfter:null,...patch});
const options={projectId:'p',pointId:'point',range};
function fixture(){
  const device={equipmentId:'e',category:'smoke',slots:[{slotId:'slot',name:'任意现场名称',allowedPointTypes:['single_point'],unit:''}],pointBindings:[{slotId:'slot',pointId:'point'}],auxiliaryMonitoring:{...createMonitoring('fireDevice'),signals:[{role:'fire',slotId:'slot',activeValue:false}]}};
  const metadata={pointId:'point',name:'原始点',unit:'',valueKind:'single_point',metadataRevisionId:'revision',metadataUnavailable:false,sourceStatus:'active',sources:[{nodeId:'node',channelId:'channel',bindingId:'input',enabled:true}],canReadRealtime:false,canReadHistory:true,historySources:['events']};
  const catalog={schemaVersion:1,purpose:'history',projectId:'p',activeRevisionId:'revision',points:[metadata],nextAfterPointId:null};
  return {device,choice:equipmentEventChoices(device)[0],metadata,catalog};
}
test('event choices use stable explicit roles and bindings, never legacy names or missing polarity',()=>{
  const {device}=fixture();assert.equal(equipmentEventChoices(device)[0].label,'火警');
  for(const mutate of [d=>delete d.auxiliaryMonitoring,d=>d.auxiliaryMonitoring.signals[0].activeValue=undefined,d=>d.pointBindings=[],d=>d.slots[0].unit='V',d=>d.slots[0].allowedPointTypes=['text'],d=>d.pointBindings.push({...d.pointBindings[0]})]){
    const changed=structuredClone(device);mutate(changed);assert.deepEqual(equipmentEventChoices(changed),[]);
  }
});
test('same nanosecond events retain exact uint64 ordering, provenance and typed values',()=>{
  const rows=[sample('9007199254740992'),sample('9007199254740993',{origin:'replay',sourceTime:{seconds:'108',nanos:9000000,precision:'millisecond',trust:'untrusted'},sourceSequence:'18446744073709551615',value:{kind:'uint64',value:'18446744073709551615'}})];
  const body=page(rows,{truncated:true,nextAfter:eventCursor(rows[1])});
  assert.deepEqual(validateEquipmentEventPage(body,options),body);
  assert.deepEqual(rows[1].event.quality.raw,quality.raw);
  assert.deepEqual(rows[1].event.sourceTime,{seconds:'108',nanos:9000000,precision:'millisecond',trust:'untrusted'});
});
test('event pages reject wrong point/project, bad provenance, repeated identity and out-of-window samples',()=>{
  for(const mutate of [b=>b.projectId='other',b=>b.pointId='other',b=>b.samples[0].projectId='other',b=>b.samples[0].event.pointId='other',b=>b.samples[0].event.origin='cache',b=>delete b.samples[0].event.sourceEventId,b=>b.samples[0].event.sourceSequence=1,b=>b.samples[0].event.receivedTime.seconds='200',b=>b.samples[0].event.receivedTime.seconds='99',b=>b.samples.push(structuredClone(b.samples[0])),b=>b.samples[0].event.sequence='0',b=>b.samples[0].event.value={kind:'uint64',value:'18446744073709551616'},b=>b.samples=Array(101).fill(b.samples[0])]){
    const body=page();mutate(body);assert.throws(()=>validateEquipmentEventPage(body,options));
  }
  for(const mutate of [b=>b.from={seconds:'90',nanos:0},b=>b.samples[0].event.sourceTime={seconds:'100',nanos:1,precision:'millisecond',trust:'trusted'},b=>b.samples[0].event.channelId='bad\n']){
    const body=page();mutate(body);assert.throws(()=>validateEquipmentEventPage(body,options));
  }
});
test('pagination checks complete ordering, original cursor and tail equality without collapsing same millisecond',()=>{
  const rows=[sample('2'),sample('3')],after=eventCursor(sample());
  assert.equal(validateEquipmentEventPage(page(rows),{...options,after}).samples.length,2);
  for(const body of [page([...rows].reverse()),page(rows,{truncated:true}),page([],{truncated:true,nextAfter:after}),page(rows,{truncated:true,nextAfter:after}),page(rows,{nextAfter:eventCursor(rows[1])})])assert.throws(()=>validateEquipmentEventPage(body,{...options,after}));
  assert.throws(()=>validateEquipmentEventPage(page([sample()]),{...options,after}));
});
test('historical polarity is applied only to original published revision and input source',()=>{
  const {choice,metadata}=fixture();assert.equal(eventRoleLabel(sample(),choice,'revision',metadata),'当时状态：火警');
  assert.equal(eventRoleLabel(sample('2',{value:{kind:'singlePoint',value:true}}),choice,'revision',metadata),'当时状态：无火警');
  for(const patch of [{effectiveConfigRevision:'old'},{bindingId:'old'},{channelId:'old'}])assert.match(eventRoleLabel(sample('2',patch),choice,'revision',metadata),/仅展示原值/);
  for(const patch of [{sourceStatus:'ambiguous'},{metadataRevisionId:'old'},{sources:[]},{metadataUnavailable:true}])assert.match(eventRoleLabel(sample(),choice,'revision',{...metadata,...patch}),/仅展示原值/);
  assert.match(eventRoleLabel({...sample(),nodeId:'old'},choice,'revision',metadata),/仅展示原值/);
  assert.match(eventRoleLabel(sample('2',{quality:{...quality,validity:'bad'}}),choice,'revision',metadata),/品质异常，仅展示原值/);
});
test('query loads exact history-scoped catalog before and after history, preserving the response',async()=>{
  const {choice,catalog}=fixture(),calls=[];
  const fetcher=async(url,request)=>{
    const u=new URL(url,'http://local');calls.push(u);assert.equal(request.cache,'no-store');assert.equal(request.credentials,'same-origin');
    if(u.pathname.endsWith('/points')){assert.equal(u.searchParams.get('purpose'),'history');assert.equal(u.searchParams.get('expectedActiveRevisionId'),'revision');assert.equal(u.searchParams.get('exactPointId'),'point');assert.equal(u.searchParams.get('limit'),'1');return new Response(JSON.stringify(catalog));}
    assert.equal(u.pathname,'/api/v1/history/events');assert.equal(u.searchParams.get('limit'),'100');assert.equal(u.searchParams.get('fromSeconds'),'100');
    return new Response(JSON.stringify(page()));
  };
  const result=await loadEquipmentEvents(createDataClient({projectId:'p',purpose:'history'},fetcher),{projectId:'p',revisionId:'revision',choice,range});
  assert.equal(result.samples[0].event.origin,'live');assert.deepEqual(calls.map(u=>u.pathname),['/api/v1/runtime/catalog/points','/api/v1/history/events','/api/v1/runtime/catalog/points']);
});
test('permission loss before or after history and catalog mutation cannot return cached or partial results',async()=>{
  const {choice,catalog}=fixture(),args={projectId:'p',revisionId:'revision',choice,range};
  for(const when of ['before','after']){
    let reads=0;
    const client={points:async()=>{reads++;if(when==='before'||reads===2)throw Object.assign(Error('已撤权'),{status:403});return catalog;},history:async()=>page()};
    await assert.rejects(loadEquipmentEvents(client,args),error=>error.status===403);
    assert.equal(reads,when==='before'?1:2);
  }
  let reads=0;await assert.rejects(loadEquipmentEvents({points:async()=>++reads===1?catalog:{...catalog,points:[{...catalog.points[0],historySources:['realtime']}]},history:async()=>page()},args),error=>error.status===409);
  await assert.rejects(loadEquipmentEvents({points:async()=>({...catalog,activeRevisionId:'new'})},args),error=>error.status===409);
});
test('unavailable event source is explicit and does not query or synthesize records',async()=>{
  const {choice,catalog}=fixture();let reads=0;
  const client={points:async()=>({...catalog,points:[{...catalog.points[0],historySources:['realtime']}]}),history:async()=>{reads++;return page();}};
  const result=await loadEquipmentEvents(client,{projectId:'p',revisionId:'revision',choice,range});
  assert.equal(result.unavailable,true);assert.deepEqual(result.samples,[]);assert.equal(reads,0);
  const controller=new AbortController();controller.abort();await assert.rejects(loadEquipmentEvents(client,{projectId:'p',revisionId:'revision',choice,range},controller.signal),{name:'AbortError'});
});
