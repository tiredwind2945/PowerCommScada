import test from 'node:test';
import assert from 'node:assert/strict';
import {createScene} from '../features/screens/model.mjs';
import {suggestStandard} from '../features/screens/standard-schemes.mjs';
import {
  allFeeders,initialScheme,numberNewFeeders,previewStandard,resizeFeeders,
  rolesForStation,roleStatus,usedEquipment
} from '../features/screens/standard-editor.mjs';
import {prepareStation,selectStation} from '../features/screens/station-plan.mjs';
import {commitStation,loadStationSnapshot} from '../features/screens/station-data.mjs';

const projectId='review',stationId='s';
const blank=()=>createScene(projectId,'main','主接线');
const equipment=(code,category='breaker')=>({
  stationId,equipmentId:'eq-'+code,name:'设备 '+code,code,category,areaId:'',configurationStatus:'ready',
  description:'',attributeDefinitions:[],attributeValues:[],slots:[],pointBindings:[]
});
function catalogue(split=true) {
  const items=[equipment('IN1')];
  if (split) items.push(equipment('IN2'),equipment('SEC'));
  for (let i=101;i<=113;i++) items.push(equipment('QS'+i,'disconnector'),equipment('QF'+i));
  return {schemaVersion:1,projectId,stations:[stationId,'other'].map(id=>({
    stationId:id,name:'站点 '+id,code:id,description:''
  })),areas:[],equipment:items};
}
const suggest=(d,plan=initialScheme(d,stationId).plan)=>suggestStandard(d,stationId,plan);
const preview=(directory,scene=blank(),plan=suggest(directory),options={})=>
  previewStandard({directory,stationId,scene,plan,mode:'append',build:true,...options});
const symbol=(scene,id)=>scene.elements.find(e=>e.primaryRef?.role==='device' && e.equipmentId===id);

test('new schemes remain unbound until suggestions, with station-scoped roles and explicit wiring consent',()=>{
  for (const split of [true,false]) {
    const d=catalogue(split),scene=blank();
    d.equipment.push({...equipment('SEC'),equipmentId:'elsewhere',stationId:'other'});
    const before=structuredClone(d),initial=initialScheme(d,stationId);
    assert.equal(initial.existing,false);
    assert.deepEqual(initial.plan.sections.map(s=>s.feeders.length),split?[6,6]:[4]);
    assert.equal(roleStatus(initial.plan).missing,split?27:9);
    assert.throws(()=>preview(d,scene,initial.plan),/待选择/);
    const plan=suggest(d,initial.plan);
    assert.equal(roleStatus(plan).error,'');
    assert(!usedEquipment(plan).includes('elsewhere'));
    assert.throws(()=>preview(d,scene,plan,{build:false}),/补建接线/);
    assert.throws(()=>preview(d,scene,plan,{mode:'local',feederIds:new Set(['eq-QF101'])}),/补建接线/);
    const result=preview(d,scene,plan);
    assert(result.changed && result.joint);
    assert.deepEqual([result.deviceCount,result.nodeCount,result.terminalCount],split?[27,28,54]:[9,10,18]);
    assert.deepEqual(result.connections.map(c=>c.id),usedEquipment(plan));
    const {nodes,devices}=result.candidate.primaryWiring;
    const names=new Map(nodes.map(n=>[n.nodeId,n.name]));
    for (const c of result.connections) {
      assert.equal(c.changed,true);
      assert.equal(c.elementId,symbol(result.scene,c.id).id);
      const {terminals}=devices.find(d=>d.equipmentId===c.id);
      const [a,b]=[1,2].map(i=>names.get(terminals.find(t=>t.number===i).nodeId));
      assert(a && b);
      assert.equal(c.detail.replace(/\s+/gu,' '),'T1 '+a+' · T2 '+b);
    }
    assert.deepEqual(d,before);
    assert.deepEqual(scene.elements,[]);
  }
});

test('resize renumbers untouched rows, preserves explicit numbers and assignments, and catches duplicate or excessive roles',()=>{
  const d=catalogue(),plan=initialScheme(d,stationId).plan;
  const empty=resizeFeeders({...plan,first:'0007'},0,2);
  assert.deepEqual(allFeeders(empty).map(f=>f.number),['0007','0008','0009','0010','0011','0012','0013','0014']);
  empty.sections[0].feeders[0]={...empty.sections[0].feeders[0],number:'0310',edited:true};
  const edited=numberNewFeeders({...empty,first:'0500'});
  assert.equal(allFeeders(edited)[0].number,'0310');
  const filled=suggest(d,plan),grown=resizeFeeders(filled,0,7);
  assert.deepEqual(grown.sections[1],filled.sections[1]);
  const extra=grown.sections[0].feeders[6];
  assert.deepEqual([extra.number,extra.isolatorId,extra.breakerId],['113','','']);
  assert.deepEqual(resizeFeeders(grown,0,6),filled);
  extra.breakerId=filled.tieId;
  assert.deepEqual(roleStatus(grown).duplicates,new Set([filled.tieId]));
  assert.throws(()=>preview(d,blank(),grown),/重复选择/);
  filled.sections[1].spares=38;
  assert.match(roleStatus(filled).error,/超过.*列/);
});

test('ambiguous choices stay unassigned, duplicate labels show identities and unresolved wiring requires manual review',()=>{
  const d=catalogue();
  d.equipment.push({...equipment('QF101'),equipmentId:'duplicate'});
  const roles=rolesForStation(d,stationId);
  assert(roles.label.get('eq-QF101').endsWith('eq-QF101'));
  assert(roles.label.get('duplicate').endsWith('duplicate'));
  assert(!roles.breaker.includes('eq-QS101'));
  assert(roles.disconnector.includes('eq-QS101'));
  const tentative=suggest(d);
  assert.equal(allFeeders(tentative)[0].breakerId,'');
  assert.equal(roleStatus(tentative).missing,1);
  allFeeders(tentative)[0].breakerId='duplicate';
  assert.equal(allFeeders(suggest(d,tentative))[0].breakerId,'duplicate');

  const {candidate}=preview(catalogue());
  candidate.primaryWiring.devices.find(e=>e.equipmentId==='eq-SEC').terminals[1].nodeId='';
  const fallback=initialScheme(candidate,stationId);
  assert.equal(fallback.existing,false);
  assert.match(fallback.notice,/分段断路器/);
  assert(usedEquipment(fallback.plan).every(id=>!id));
  assert(usedEquipment(suggest(candidate,fallback.plan)).every(id=>!id));
});

test('reopening wiring preserves node identities, bound slots, symbol bindings and the scope of local alignment',()=>{
  const d=catalogue(),device=d.equipment.find(e=>e.code==='QF102');
  device.slots.push({slotId:'position',name:'位置',unit:'',allowedPointTypes:['single_point'],required:true});
  device.pointBindings.push({bindingId:'bind1',slotId:'position',pointId:'point1'});
  const {scene,candidate}=preview(d);
  const breaker=symbol(scene,device.equipmentId);
  breaker.binding={nodeId:'node',pointId:'point1',property:'state',unit:'',decimals:0,states:[]};
  const original=structuredClone(scene);
  const {plan,existing}=initialScheme(candidate,stationId);
  assert(existing);
  const choices=rolesForStation(candidate,stationId);
  assert.deepEqual(plan.sections.map(s=>s.nodeId),choices.buses.map(b=>b.nodeId));
  const ids=new Set(choices.nodes.map(n=>n.nodeId));
  assert(allFeeders(plan).every(f=>ids.has(f.middleId) && ids.has(f.endId)));
  const result=preview(candidate,scene,plan,{build:false,mode:'reflow'});
  assert.deepEqual(result.candidate,candidate);
  assert.deepEqual(result.candidate.equipment,d.equipment);
  assert.deepEqual(result.scene,original);
  assert(!result.changed && !result.joint && result.connections.every(c=>!c.changed));
  const local=preview(candidate,scene,plan,{build:false,mode:'local',feederIds:new Set([device.equipmentId])});
  assert.deepEqual(local.connections.map(c=>c.id),['eq-QS102','eq-QF102']);
  assert.deepEqual([local.deviceCount,local.terminalCount],[2,4]);
});

test('adding feeder 113 consumes the spare after reopening and reducing the selected scope never deletes wiring',()=>{
  const d=catalogue(),plan=suggest(d);
  plan.sections[1].spares=1;
  const {candidate,scene}=preview(d,blank(),plan);
  const restored=initialScheme(candidate,stationId).plan;
  const expanded=suggest(candidate,resizeFeeders(restored,1,7));
  const added=preview(candidate,scene,expanded);
  assert.deepEqual(added.connections.filter(c=>c.changed).map(c=>c.id),['eq-QS113','eq-QF113']);
  assert.equal(added.terminalCount,58);
  assert.deepEqual(added.scene.elements.slice(0,scene.elements.length),scene.elements);
  const smaller=resizeFeeders(initialScheme(added.candidate,stationId).plan,1,6);
  const retained=preview(added.candidate,added.scene,smaller,{build:false});
  assert.deepEqual(retained.candidate,added.candidate);
  assert.deepEqual(retained.scene,added.scene);
  assert(!retained.changed && !retained.joint);
});

// A saved blank sheet plus an equipment draft. Keep the read snapshots detached
// from writes so a mutated preview cannot silently change the mock's baseline.
async function review() {
  const state={directory:catalogue(),scene:blank(),revision:5,version:2,row:3};
  const header=()=>({projectId,revisionId:'draft',revisionRowVersion:String(state.revision)});
  const entries=()=>[{screenId:'main',rowVersion:String(state.row)}];
  const written=[],local=new Map();
  const args={
    signal:new AbortController().signal,context:{actorUserId:'engineer',projectId,revisionId:'draft'},
    storage:{getItem:k=>local.get(k),setItem:(k,v)=>local.set(k,v),removeItem:k=>local.delete(k)},
    client:{draft:async()=>({...header(),directory:structuredClone(state.directory),rowVersion:String(state.version)})},
    screens:{
      completeList:async()=>({...header(),complete:true,screens:entries()}),
      get:async()=>({...header(),scene:structuredClone(state.scene),rowVersion:String(state.row)}),
      saveBatch:async(operationId,items,expected,signal,wiring)=>{
        written.push(structuredClone({items,expected,wiring}));
        state.directory=structuredClone(wiring.directory);
        state.scene=structuredClone(items[0].scene);
        state.revision+=2;
        state.version++;
        state.row++;
        return {...header(),schemaVersion:1,operationId,directoryRowVersion:String(state.version),screens:entries()};
      }
    }
  };
  const source=await loadStationSnapshot({...args,screenId:'main',rowVersion:'3'});
  const original=source.records[0].scene,d=source.base.directory,scheme=suggest(d);
  scheme.sections[0].feeders.reverse();
  scheme.sections[1].spares=2;
  const result=preview(d,original,scheme);
  const options={kind:'standard',local:structuredClone(original),candidate:result.candidate,merged:result.scene,
    standardChanges:result.changes,cards:false};
  return {args,state,written,source,options,confirmed:structuredClone(result)};
}

test('station review and joint commit preserve the confirmed column order, labels, bus taps, wiring and versions',async()=>{
  const {args,written,source,options,confirmed}=await review();
  const prepared=prepareStation(source,stationId,options),plan=selectStation(prepared);
  assert.deepEqual(prepared.errors,[]);
  assert.deepEqual(plan.blockers,[]);
  assert(plan.ready && plan.joint);
  assert.deepEqual(plan.proposed.get('main'),confirmed.scene);
  assert.equal(plan.updated[0].changes[0].action,'标准成图');
  assert.deepEqual(plan.updated[0].changes.slice(1),confirmed.changes);
  assert.deepEqual(written,[]);
  const saved=await commitStation({...args,source,plan});
  assert.deepEqual(written,[{expected:'5',items:[{scene:confirmed.scene,expectedScreenRowVersion:'3'}],
    wiring:{schemaVersion:1,expectedDirectoryRowVersion:'2',directory:confirmed.candidate}}]);
  assert.deepEqual(saved.records[0].scene,confirmed.scene);
  assert.deepEqual(saved.base.directory,confirmed.candidate);
  assert.deepEqual(source.records[0].scene.elements,[]);
  assert(!source.base.directory.primaryWiring);
});

test('joint review requires the saved current sheet and forbids dirty, substituted or omitted previews',async()=>{
  const {args,written,source,options}=await review();
  const prepare=changes=>prepareStation(source,stationId,{...options,...changes});
  assert.throws(()=>prepare({local:{...options.local,name:'未保存'}}),/与已保存版本不一致/);
  assert.throws(()=>prepare({local:{...options.local,screenId:'new'}}),/请先保存/);
  for (const merged of [null,{...options.merged,screenId:'other'},{...options.merged,projectId:'other'},
    {...options.merged,collector:{}}]) assert.throws(()=>prepare({merged}),/普通画面/);
  const plan=selectStation(prepare(),new Set(['other']));
  assert.equal(plan.ready,false);
  assert(plan.blockers.some(message=>message.includes('请选中标准方案对应的画面')));
  await assert.rejects(commitStation({...args,source,plan}),/阻止保存/);
  const unsaved={...source,base:{...source.base,rowVersion:'0'}};
  assert(selectStation(prepareStation(unsaved,stationId,options)).blockers.some(b=>b.includes('请先保存设备目录')));
  assert.deepEqual(written,[]);
});

test('stale previews and changes to any reviewed version prevent joint writes',async()=>{
  const {args,written,state,source,options}=await review();
  await assert.rejects(loadStationSnapshot({...args,base:{...source.base,rowVersion:'1'}}),/已失效/);
  await assert.rejects(loadStationSnapshot({...args,screenId:'main',rowVersion:'1'}),/重新读取/);
  const plan=selectStation(prepareStation(source,stationId,options));
  assert(plan.ready);
  for (const version of ['revision','version','row']) {
    state[version]++;
    await assert.rejects(commitStation({...args,source,plan}),/已变化/);
    state[version]--;
  }
  assert.deepEqual(written,[]);
});
