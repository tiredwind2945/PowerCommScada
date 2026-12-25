import test from 'node:test';
import assert from 'node:assert/strict';
import {collectBindings,createScene,validateScene} from '../features/screens/model.mjs';
import {auditEquipment} from '../features/screens/equipment-audit.mjs';
import {initialScheme,previewStandard} from '../features/screens/standard-editor.mjs';
import {suggestStandard} from '../features/screens/standard-schemes.mjs';
import {
  bulkPointChoices,pointDefaults,pointRequests,pointTargets,readSchemePoints,
  restrictChoices,schemeMatches,selectPoint,withStandardPoints
} from '../features/screens/standard-points.mjs';
import {assertPointReview,pointSignature,refreshPointReview} from '../features/screens/standard-point-review.mjs';
import {prepareStation,selectStation} from '../features/screens/station-plan.mjs';
import {commitStation,loadStationSnapshot} from '../features/screens/station-data.mjs';

const projectId='review',stationId='station',screenId='main',revisionId='draft';
const page={projectId,revisionId,revisionRowVersion:'5'};
const blank=()=>createScene(projectId,screenId,'10 kV 主接线');
const units={position:'',current:'A',power:'kW',reactive:'kvar',voltage:'kV',trip:'',aux:'A'};
const row=(rows,key)=>rows.find(r=>r.key===key);
const binding=(s,id,role)=>s.elements.find(e=>e.equipmentId===id && e.bindingSlot?.key===role);
const matches=(r,c,p)=>schemeMatches(r,stationId,pointTargets(r),c,p);
const apply=(r,c,p)=>withStandardPoints(r,stationId,c,p);

function fixture() {
  const equipment=[],points=new Map();
  function add(code,category='breaker') {
    const slots=[],pointBindings=[];
    const roles=category==='breaker'?['position','current','power','reactive','voltage']:['position'];
    if (code==='QF101') roles.push('trip','aux');
    for (const slotId of roles) {
      const type=['position','trip'].includes(slotId)?'single_point':'analog';
      const pointId=code+'-'+slotId,unit=units[slotId];
      slots.push({slotId,name:slotId,allowedPointTypes:[type],unit,required:true});
      pointBindings.push({bindingId:'b-'+pointId,pointId,slotId});
      points.set(pointId,{pointId,type,unit,nodes:['source'],name:'测点'});
    }
    equipment.push({equipmentId:code,stationId,name:code,category,code,description:'',areaId:'',
      configurationStatus:'ready',attributeDefinitions:[],attributeValues:[],slots,pointBindings});
  }
  add('IN1');add('IN2');add('SEC');
  for (let i=101;i<=112;i++) {add('QF'+i);add('QS'+i,'disconnector');}
  const directory={schemaVersion:1,projectId,stations:[{stationId,name:'东站',code:'E',description:''}],areas:[],equipment};
  const plan=suggestStandard(directory,stationId,initialScheme(directory,stationId).plan);
  const result=previewStandard({directory,stationId,plan,build:true,scene:blank()});
  const targets=pointTargets(result),config=pointDefaults(targets);
  return {result,config,points,directory,targets};
}

function selectAll(result,config,points) {
  const rows=matches(result,config,points);
  const choices=bulkPointChoices(rows,config.choices);
  return {...config,choices:bulkPointChoices(rows,choices,'normal')};
}
function reopen(result,options={}) {
  const {scene,candidate:directory}=result,plan=initialScheme(directory,stationId).plan;
  return previewStandard({directory,stationId,scene,plan,build:false,...options});
}

test('12 feeders default to 36 displays, preview is opt-in and all 36 bindings survive reopening',()=>{
  const {result,config,points,targets}=fixture();
  const original=structuredClone(result);
  assert.deepEqual([...config.scopes],['feeder']);
  assert.equal(targets.length,27);
  assert.equal(pointRequests(targets,config).length,36);
  const rows=matches(result,config,points);
  assert.equal(rows.filter(r=>r.status==='unique').length,24);
  assert.equal(rows.filter(r=>r.status==='choose' && r.autoPolarity).length,12);
  const untouched=apply(result,config,points);
  assert.equal(untouched.scene,result.scene);
  assert.equal(untouched.measurements.outstanding,36);
  const analog={...config,choices:bulkPointChoices(rows,config.choices)};
  assert.equal(analog.choices.size,24);
  assert.equal(config.choices.size,0);
  const preview=apply(result,analog,points);
  assert.equal(preview.measurements.positions,0);
  assert.equal(preview.measurements.outstanding,12);
  const chosen=apply(result,selectAll(result,config,points),points);
  assert.deepEqual(result,original);
  assert.equal(chosen.scene.elements.length,212);
  assert.equal(chosen.measurements.positions,12);
  assert.equal(chosen.measurements.values,24);
  assert.equal(chosen.measurements.outstanding,0);
  assert.equal(chosen.pointReview.size,36);
  assert.equal(collectBindings(chosen.scene).length,36);
  assert.deepEqual(validateScene(chosen.scene),[]);
  assert.equal(chosen.measurements.readings.length,36);
  for (const r of chosen.measurements.readings) {
    const e=chosen.scene.elements.find(item=>item.id===r.elementId);
    assert(r.source.includes(e.binding.pointId));
    assert.equal(chosen.pointReview.get(e.binding.pointId),pointSignature(points.get(e.binding.pointId)));
  }
  const open=reopen(structuredClone(chosen)),again=apply(open,pointDefaults(pointTargets(open)),points);
  assert.equal(again.measurements.kept,36);
  assert.equal(again.measurements.outstanding,0);
  assert.equal(again.measurements.positions+again.measurements.values,0);
  assert(!again.changed && !again.joint);
  assert.deepEqual(again.changes,[]);
  assert.deepEqual(again.scene,chosen.scene);
});

test('withdrawn roles and scopes discard their choices, and isolation switches expose only position',()=>{
  const {result,config,points,targets}=fixture();
  const full={...config,scopes:new Set(['incoming','feeder','isolator','tie']),
    roles:new Set(['position','current','power','reactive','voltage'])};
  const all=selectAll(result,full,points);
  assert.equal(all.choices.size,15*5+12);
  assert(pointRequests(targets,full).filter(r=>r.scope==='isolator').every(r=>r.role==='position'));
  const narrowed=restrictChoices(targets,{...all,roles:new Set(['voltage','reactive']),scopes:new Set(['tie','incoming'])});
  assert.deepEqual([...narrowed.choices.keys()].sort(),
    ['IN1/reactive','IN1/voltage','IN2/reactive','IN2/voltage','SEC/reactive','SEC/voltage']);
  const reopened=restrictChoices(targets,{...full,choices:narrowed.choices});
  assert.deepEqual(reopened.choices,narrowed.choices);
  const chosen=apply(result,narrowed,points);
  assert.equal(chosen.measurements.values,6);
  assert.equal(chosen.measurements.positions,0);
  assert(!binding(chosen.scene,'QF101','voltage'));
  assert.equal(binding(chosen.scene,'SEC','reactive').binding.unit,'kvar');
  assert.equal(binding(chosen.scene,'IN1','voltage').binding.unit,'kV');
  assert.throws(()=>apply(result,{...narrowed,choices:all.choices},points),/取消|确认/);
});

test('local alignment offers only the selected feeder and fetches just its device points from authorized pages',async()=>{
  const {result,points}=fixture(),controller=new AbortController(),{signal}=controller;
  const local=reopen(result,{mode:'local',feederIds:new Set(['QF111'])});
  const targets=pointTargets(local),config=pointDefaults(targets);
  assert.deepEqual(targets.map(t=>t.equipmentId),['QF111','QS111']);
  const searches=[];
  const screens={points:async({search})=>{
    searches.push(search);
    return {...page,points:[...points.values()].filter(p=>p.pointId.includes(search)),nextAfterPointId:null};
  }};
  const current=await readSchemePoints(screens,page,local,signal);
  assert.equal(current.size,6);
  assert(searches.every(id=>id.startsWith('QF111-') || id.startsWith('QS111-')));
  const chosen=apply(local,selectAll(local,config,current),current);
  assert.equal(collectBindings(chosen.scene).length,3);
  assert(chosen.changed && !chosen.joint);
  assert(chosen.scene.elements.filter(e=>e.binding).every(e=>e.equipmentId==='QF111'));
  await assert.rejects(readSchemePoints(screens,{...page,revisionRowVersion:'4'},local,signal),/不一致/);
  controller.abort();
  await assert.rejects(readSchemePoints(screens,page,local,signal),{name:'AbortError'});
});

test('missing, conflicting and multi-source points are excluded from bulk choices and partial polarity is never applied',()=>{
  const {result,config,points}=fixture();
  points.delete('QF101-current');
  points.get('QF102-power').nodes.push('standby');
  points.get('QF103-power').unit='MW';
  const rows=matches(result,config,points);
  assert.equal(row(rows,'QF101/current').status,'missing');
  assert.equal(row(rows,'QF102/power').status,'choose');
  assert.equal(row(rows,'QF103/power').status,'conflict');
  const manual=new Map([['QF104/position',selectPoint(row(rows,'QF104/position').options[0],{polarity:'inverse'})]]);
  const all=selectAll(result,{...config,choices:manual},points);
  assert.equal(all.choices.size,33);
  for (const key of ['QF101/current','QF102/power','QF103/power']) assert(!all.choices.has(key));
  all.choices.set('QF102/power',selectPoint(row(rows,'QF102/power').options.find(o=>o.nodeId==='standby')));
  const partial=apply(result,all,points);
  assert.equal(partial.measurements.outstanding,2);
  assert.equal(binding(partial.scene,'QF102','power').binding.nodeId,'standby');
  assert.equal(binding(partial.scene,'QF104','position').binding.states.find(s=>s.meaning==='open').value,'1');
  assert(!binding(partial.scene,'QF101','current'));
  assert(!binding(partial.scene,'QF103','power'));
  all.choices.set('QF104/position',selectPoint(row(rows,'QF104/position').options[0]));
  assert.throws(()=>apply(result,all,points),/分合语义/);
  assert.equal(collectBindings(result.scene).length,0);
});

test('same-device slot substitution is rejected even with equal units, while auxiliary states have independent ownership',()=>{
  const {result,config,points}=fixture();
  const selected=apply(result,selectAll(result,config,points),points);
  const {scene,candidate}=selected;
  const contact=binding(scene,'QF101','position'),current=binding(scene,'QF101','current');
  const errors=()=>auditEquipment(scene,candidate,points,new Set(['QF101'])).issues.filter(i=>i.severity==='error');
  contact.statusBindings={trip:{...contact.binding,pointId:'QF101-trip'}};
  assert.deepEqual(errors(),[]);
  contact.statusBindings.trip.pointId='QF102-position';
  assert(errors().some(i=>i.code==='foreignPoint' && i.elementId===contact.id));
  contact.statusBindings.trip.pointId='QF101-trip';
  current.binding.pointId='QF101-aux';
  contact.binding.pointId='QF101-trip';
  for (const item of [current,contact])
    assert(errors().some(i=>i.code==='slotMismatch' && i.elementId===item.id && i.slotId===item.bindingSlot.key));
  const rows=matches(selected,config,points);
  assert.equal(row(rows,'QF101/current').status,'conflict');
  assert.equal(row(rows,'QF101/position').status,'conflict');
  current.binding.pointId='QF101-current';
  contact.binding.pointId='QF101-position';
  assert.deepEqual(errors(),[]);
  const definition=candidate.equipment.find(e=>e.equipmentId==='QF101').slots.find(s=>s.slotId==='current');
  definition.unit='kA';
  assert(errors().some(i=>i.code==='slotMismatch' && i.elementId===current.id));
  definition.unit='A';
  definition.allowedPointTypes=['single_point'];
  assert(errors().some(i=>i.code==='slotMismatch' && i.elementId===current.id));
  definition.allowedPointTypes=['analog'];
  assert.deepEqual(errors(),[]);
  current.bindingSlot.key='removed';
  assert(errors().some(i=>i.code==='missingSlot' && i.elementId===current.id));
});

// The point directory is intentionally independent of the revision headers.
// A change in authorization or source options must invalidate the existing
// confirmation even if the station's revision and all row versions are equal.
async function review() {
  const {result,config,points,directory}=fixture();
  points.get('QF106-current').nodes.push('alternate');
  const selected=selectAll(result,config,points);
  const extra=row(matches(result,selected,points),'QF106/current');
  selected.choices.set(extra.key,selectPoint(extra.options.find(o=>o.nodeId==='alternate')));
  const confirmed=apply(result,selected,points);
  const state={revision:5,row:3,version:2,directory,scene:blank(),points:structuredClone(points)};
  const header=()=>({...page,revisionRowVersion:String(state.revision)});
  const entries=()=>[{screenId,rowVersion:String(state.row)}];
  const writes=[],store=new Map(),requests=[];
  const args={
    signal:new AbortController().signal,
    context:{projectId,revisionId,actorUserId:'reviewer'},
    storage:{getItem:k=>store.get(k),setItem:(k,v)=>store.set(k,v),removeItem:k=>store.delete(k)},
    client:{draft:async()=>({...header(),rowVersion:String(state.version),directory:structuredClone(state.directory)})},
    screens:{
      completeList:async()=>({...header(),complete:true,screens:entries()}),
      get:async()=>({...header(),rowVersion:String(state.row),scene:structuredClone(state.scene)}),
      points:async({search,afterPointId})=>{
        requests.push(search);
        if (state.denied) throw Object.assign(Error('点位访问已撤销'),{status:403});
        const remaining=[...state.points.keys()].sort().filter(id=>id>afterPointId && id.includes(search));
        const ids=remaining.slice(0,25);
        return {...header(),points:ids.map(id=>structuredClone(state.points.get(id))),
          nextAfterPointId:remaining.length>ids.length?ids.at(-1):null};
      },
      saveBatch:async(operationId,items,expected,signal,wiring)=>{
        writes.push(structuredClone({items,expected,wiring}));
        state.directory=structuredClone(wiring.directory);
        state.scene=structuredClone(items[0].scene);
        state.revision+=2;
        state.row++;
        state.version++;
        return {...header(),schemaVersion:1,operationId,screens:entries(),directoryRowVersion:String(state.version)};
      }
    }
  };
  const source=await loadStationSnapshot({...args,screenId,rowVersion:'3'});
  const options={kind:'standard',local:blank(),candidate:confirmed.candidate,merged:confirmed.scene,
    pointReview:confirmed.pointReview,standardChanges:confirmed.changes,cards:false};
  const plan=selectStation(prepareStation(source,stationId,options));
  assert.deepEqual(plan.blockers,[]);
  assert(plan.ready && plan.joint);
  assert.deepEqual(plan.pointReview,confirmed.pointReview);
  requests.length=0;
  return {args,state,source,options,plan,confirmed,writes,store,requests};
}

test('point review is insensitive to source ordering and labels, then station commit writes the exact confirmed display bindings',async()=>{
  const {args,state,source,plan,confirmed,writes,requests}=await review();
  const point=state.points.get('QF106-current');
  point.nodes.reverse();
  point.name='新点名';
  assert.equal(pointSignature(point),confirmed.pointReview.get(point.pointId));
  assertPointReview(plan.pointReview,state.points);
  const saved=await commitStation({...args,source,plan});
  assert(requests.length>0);
  assert.equal(writes.length,1);
  assert.deepEqual(writes[0].items,[{scene:confirmed.scene,expectedScreenRowVersion:'3'}]);
  assert.deepEqual(writes[0].wiring,{schemaVersion:1,expectedDirectoryRowVersion:'2',directory:confirmed.candidate});
  assert.deepEqual(saved.records[0].scene,confirmed.scene);
  assert.equal(binding(saved.records[0].scene,'QF106','current').binding.nodeId,'alternate');
  assert.equal(saved.records[0].scene.elements.length,212);
});

test('joint review and pre-write recheck refuse lost access, changed point type/unit, new sources and removed alternatives',async()=>{
  const {args,state,source,options,plan,writes,store}=await review();
  const original=structuredClone(state.points);
  const stale=/授权|来源|类型|单位/;
  for (const mutate of [
    p=>p.delete('QF101-position'),
    p=>{p.get('QF101-current').unit='mA';},
    p=>{p.get('QF101-position').type='double_point';},
    p=>{p.get('QF101-power').nodes.push('new-source');},
    p=>{p.get('QF106-current').nodes=['alternate'];},
    p=>{p.get('QF106-current').nodes=['source'];}
  ]) {
    state.points=structuredClone(original);
    mutate(state.points);
    assert.throws(()=>prepareStation({...source,points:state.points},stationId,options),stale);
    await assert.rejects(commitStation({...args,source,plan}),stale);
  }
  state.points=original;
  state.denied=true;
  await assert.rejects(commitStation({...args,source,plan}),{status:403});
  assert.equal(store.size,0);
  assert.deepEqual(writes,[]);
  assert.equal(state.revision,5);
  assert.deepEqual(state.scene,blank());
});

test('screen-only point review skips empty selections and rejects stale page versions or cancellation',async()=>{
  const {args,state,plan,requests}=await review();
  await refreshPointReview(new Map(),args.screens,page,args.signal);
  assert.equal(requests.length,0);
  await refreshPointReview(plan.pointReview,args.screens,page,args.signal);
  assert(requests.length);
  state.revision++;
  await assert.rejects(refreshPointReview(plan.pointReview,args.screens,page,args.signal),/不一致/);
  await assert.rejects(refreshPointReview(plan.pointReview,args.screens,page,AbortSignal.abort()),{name:'AbortError'});
});
