import test from 'node:test';
import assert from 'node:assert/strict';
import {equipmentTrendChoices,loadEquipmentTrends,validateEquipmentTrendPage,plotEquipmentTrend,trendSampleReason} from '../features/auxiliary/equipment-trends.mjs';
import {createMonitoring,monitoringProfile} from '../features/auxiliary/monitoring.mjs';
import {createDataClient} from '../features/data/client.mjs';

const range={from:{seconds:'100',nanos:0},through:{seconds:'200',nanos:0}},quality={validity:'good',freshness:'fresh',test:false,substituted:false,raw:{protocol:'iec104',bits:'0'}};
function fixture(profile='arrester',role='dischargeCount'){
  const definition=monitoringProfile(profile).roles.find(item=>item.id===role),slot={slotId:'slot',name:'现场任意名称',allowedPointTypes:definition.types,unit:definition.units[0]};
  const device={equipmentId:'e',slots:[slot],pointBindings:[{slotId:'slot',pointId:'point'}],auxiliaryMonitoring:{...createMonitoring(profile),signals:[{role,slotId:'slot'}]}};
  const choice=equipmentTrendChoices(device)[0],metadata={pointId:'point',name:'量测',unit:slot.unit,valueKind:definition.types[0],metadataRevisionId:'r',metadataUnavailable:false,sourceStatus:'active',canReadHistory:true,canReadRealtime:false,historySources:['realtime'],sources:[{nodeId:'n',channelId:'c',bindingId:'input',enabled:true}]};
  return {device,choice,metadata};
}
function sample(sequence='1',value={kind:'uint64',value:'18446744073709551614'},patch={}){
  return {nodeId:'n',instanceId:'instance',streamId:'stream',configRevision:'r',sessionEpoch:'9007199254740993',sequence,point:{pointId:'point',bindingId:'input',channelId:'c',sourceGeneration:'18446744073709551615',value,quality:structuredClone(quality),sourceTime:null,receivedTime:{seconds:'110',nanos:100},...patch}};
}
const page=(samples=[sample()],patch={})=>({schemaVersion:1,projectId:'p',from:range.from,through:range.through,sampling:'raw',requestedMaxSamples:100,limitPerPoint:100,series:[{pointId:'point',truncated:false,samples}],...patch});
const args={projectId:'p',pointIds:['point'],range};
test('professional choices use explicit numeric roles and retain slot units; no boolean/text reinterpretation',()=>{
  for(const [profile,role] of [['fireWater','level'],['transformer','ironCurrent'],['gis','density'],['arrester','dischargeCount'],['breaker','operationCount'],['dcPower','voltage'],['ups','load']]){
    const f=fixture(profile,role);assert.equal(f.choice.label,monitoringProfile(profile).roles.find(item=>item.id===role).label);assert.equal(f.choice.pointId,'point');assert.equal(f.choice.unit,f.device.slots[0].unit);
  }
  for(const [profile,role] of [['fireDevice','fire'],['patrol','result']])assert.equal(fixture(profile,role).choice,undefined);
  const f=fixture();f.device.slots[0].unit='MPa';assert.deepEqual(equipmentTrendChoices(f.device),[]);
});
test('uint64 neighbors above 2^53 keep distinct coordinates and exact axis strings',()=>{
  const {choice,metadata}=fixture(),rows=[sample(),sample('2',{kind:'uint64',value:'18446744073709551615'})];
  const plot=plotEquipmentTrend(rows,choice,'r',metadata,range);
  assert.equal(plot.minimum,'18446744073709551614');assert.equal(plot.maximum,'18446744073709551615');assert.deepEqual(plot.points.map(point=>point.y),[176,16]);assert.equal(plot.points[0].x,102.4);
  assert.deepEqual(rows[0].point.value,{kind:'uint64',value:'18446744073709551614'});
});
test('signed integers and tiny fixed decimals remain ordered without float coercion',()=>{
  const {choice,metadata}=fixture();
  for(const [values,low,high] of [
    [[{kind:'int64',value:'-9223372036854775808'},{kind:'int64',value:'-9223372036854775807'}],'-9223372036854775808','-9223372036854775807'],
    [[{kind:'decimal',coefficient:'1',scale:18},{kind:'decimal',coefficient:'2',scale:18}],'0.000000000000000001','0.000000000000000002'],
    [[{kind:'decimal',coefficient:'-100',scale:2},{kind:'int64',value:'-1'}],'-1.00','-1.00']]){
    const plot=plotEquipmentTrend(values.map((value,i)=>sample(String(i+1),value)),choice,'r',metadata,range);
    assert.equal(plot.minimum,low);assert.equal(plot.maximum,high);assert.ok(plot.points.every(point=>Number.isFinite(point.y)));
  }
});
test('finite float extremes and mixed integer/decimal types scale to finite display coordinates',()=>{
  const {choice,metadata}=fixture('transformer','oilTemperature');
  const rows=[sample('1',{kind:'float64',value:Number.MIN_VALUE}),sample('2',{kind:'float64',value:Number.MAX_VALUE}),sample('3',{kind:'float64',value:-Number.MAX_VALUE}),sample('4',{kind:'decimal',coefficient:'1',scale:18})];
  const plot=plotEquipmentTrend(rows,choice,'r',metadata,range);assert.equal(plot.points.length,4);assert.ok(plot.points.every(point=>Number.isFinite(point.x)&&Number.isFinite(point.y)&&point.y>=16&&point.y<=176));
});
test('old revision/source and bad quality never enter current-unit plot but original rows remain',()=>{
  const {choice,metadata}=fixture(),rows=[sample(),{...sample('2'),configRevision:'old'},sample('3',undefined,{bindingId:'old'}),sample('4',undefined,{quality:{...quality,validity:'bad'}}),sample('5',{kind:'text',value:'原始诊断文本'})];
  const copy=structuredClone(rows),plot=plotEquipmentTrend(rows,choice,'r',metadata,range);
  assert.equal(plot.points.length,1);assert.deepEqual(plot.omissions.map(item=>item.count),[2,1,1]);assert.deepEqual(rows,copy);
  assert.match(trendSampleReason(rows[0],choice,'r',{...metadata,unit:'V'}),/单位待核对/);
  assert.equal(plotEquipmentTrend([],choice,'r',metadata,range).points.length,0);
});
test('history page validates raw mode, budgets, full typed provenance and exact range',()=>{
  assert.deepEqual(validateEquipmentTrendPage(page(),args),page());
  for(const mutate of [b=>b.projectId='other',b=>b.sampling='preserveBreaks',b=>b.limitPerPoint=99,b=>b.requestedMaxSamples=200,b=>b.from={seconds:'99',nanos:0},b=>b.series[0].pointId='other',b=>b.series[0].truncated=true,b=>b.series[0].samples[0].point.sourceTime={seconds:'109',nanos:1,precision:'second',trust:'trusted'},b=>b.series[0].samples[0].instanceId='bad\n',b=>b.series[0].samples[0].point.value={kind:'uint64',value:'18446744073709551616'},b=>b.series[0].samples[0].point.receivedTime.seconds='200']){
    const body=page();mutate(body);assert.throws(()=>validateEquipmentTrendPage(body,args));
  }
});
test('same nanosecond ordering uses uint64 identity and rejects duplicate stream records',()=>{
  const rows=[sample('9007199254740992'),sample('9007199254740993')];assert.equal(validateEquipmentTrendPage(page(rows),args).series[0].samples.length,2);
  assert.throws(()=>validateEquipmentTrendPage(page([...rows].reverse()),args));assert.throws(()=>validateEquipmentTrendPage(page([rows[0],rows[0]]),args));
  const many=Array.from({length:100},(_,i)=>sample(String(i+1)));assert.equal(validateEquipmentTrendPage(page(many,{series:[{pointId:'point',truncated:true,samples:many}]}),args).series[0].truncated,true);
});
test('four point budget is shared and neither extra series nor per-point overflow is accepted',()=>{
  const pointIds=['a','b','c','d'],body=page([],{limitPerPoint:25,series:pointIds.map(pointId=>({pointId,truncated:true,samples:Array.from({length:25},(_,i)=>sample(String(i+1),undefined,{pointId}))}))});
  assert.equal(validateEquipmentTrendPage(body,{...args,pointIds}).series.reduce((sum,series)=>sum+series.samples.length,0),100);
  const overflow=structuredClone(body);overflow.series[0].samples.push(sample('26',undefined,{pointId:'a'}));assert.throws(()=>validateEquipmentTrendPage(overflow,{...args,pointIds}));
  const extra=structuredClone(body);extra.series[3].pointId='other';assert.throws(()=>validateEquipmentTrendPage(extra,{...args,pointIds}));
});
test('query traverses exact history catalogs before/after one bounded multi-point request',async()=>{
  const {choice,metadata}=fixture(),requests=[];
  const fetcher=async(url,request)=>{
    const u=new URL(url,'http://local');requests.push(u);assert.equal(request.cache,'no-store');assert.equal(request.credentials,'same-origin');
    if(u.pathname.includes('/catalog/')){assert.equal(u.searchParams.get('purpose'),'history');assert.equal(u.searchParams.get('exactPointId'),'point');assert.equal(u.searchParams.get('expectedActiveRevisionId'),'r');return new Response(JSON.stringify({schemaVersion:1,purpose:'history',projectId:'p',activeRevisionId:'r',points:[metadata],nextAfterPointId:null}));}
    assert.equal(u.pathname,'/api/v1/history/trends');assert.equal(u.searchParams.get('maxSamples'),'100');assert.equal(u.searchParams.get('sampling'),'raw');return new Response(JSON.stringify(page()));
  };
  const result=await loadEquipmentTrends(createDataClient({projectId:'p',purpose:'history'},fetcher),{projectId:'p',revisionId:'r',choices:[choice],range});
  assert.equal(result.series[0].samples[0].point.value.value,'18446744073709551614');assert.equal(requests.length,3);
});
test('selected roles sharing a point deduplicate reads and retain separate role units',async()=>{
  const {choice,metadata}=fixture();let catalogs=0,histories=0;
  const client={points:async()=>{catalogs++;return {activeRevisionId:'r',points:[metadata]};},trends:async ids=>{histories++;assert.deepEqual(ids,['point']);return page();}};
  await loadEquipmentTrends(client,{projectId:'p',revisionId:'r',choices:[choice,{...choice,slotId:'other'}],range});assert.equal(catalogs,2);assert.equal(histories,1);
});
test('revocation, metadata change and one unavailable point cannot yield partial comparison',async()=>{
  const {choice,metadata}=fixture(),args={projectId:'p',revisionId:'r',choices:[choice],range};
  for(const mutate of [p=>p.canReadHistory=false,p=>p.unit='V',p=>p.valueKind='text',p=>p.historySources=['events']]){
    const point=structuredClone(metadata);mutate(point);let reads=0;
    await assert.rejects(loadEquipmentTrends({points:async()=>({activeRevisionId:'r',points:[point]}),trends:async()=>{reads++;return page();}},args));assert.equal(reads,0);
  }
  let calls=0;await assert.rejects(loadEquipmentTrends({points:async()=>{if(++calls===2)throw Object.assign(Error('撤权'),{status:403});return {activeRevisionId:'r',points:[metadata]};},trends:async()=>page()},args),error=>error.status===403);
  calls=0;await assert.rejects(loadEquipmentTrends({points:async()=>({activeRevisionId:'r',points:[{...metadata,name:++calls===1?'旧':'新'}]}),trends:async()=>page()},args),error=>error.status===409);
  await assert.rejects(loadEquipmentTrends({}, {...args,choices:Array(5).fill(choice)}),error=>error.status===400);
});
test('cancellation and failed catalog abort sibling requests, without fallback results',async()=>{
  const {choice}=fixture(),controller=new AbortController();controller.abort();
  await assert.rejects(loadEquipmentTrends({}, {projectId:'p',revisionId:'r',choices:[choice],range},controller.signal),{name:'AbortError'});
  let aborted=false;
  const client={points:async(fields,signal)=>fields.exactPointId==='point'?Promise.reject(Object.assign(Error('撤权'),{status:403})):new Promise((resolve,reject)=>signal.addEventListener('abort',()=>{aborted=true;reject(new DOMException('取消','AbortError'));},{once:true}))};
  await assert.rejects(loadEquipmentTrends(client,{projectId:'p',revisionId:'r',choices:[choice,{...choice,slotId:'second',pointId:'other'}],range}),error=>error.status===403);assert.equal(aborted,true);
});
