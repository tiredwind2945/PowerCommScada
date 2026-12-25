import test from 'node:test';
import assert from 'node:assert/strict';
import {createElement,createScene,moveElements,validateScene,collectBindings} from '../features/screens/model.mjs';
import {addDrawingLayer,changeDrawingLayer,editorLayers} from '../features/screens/drawing-layers.mjs';
import {elementBounds} from '../features/screens/geometry.mjs';
import {reversePrimary} from '../features/screens/primary-reverse.mjs';
import {prepareDirect} from '../features/screens/primary-direct.mjs';
import {connectPorts} from '../features/screens/wiring.mjs';
import {initialScheme,previewStandard,resizeFeeders} from '../features/screens/standard-editor.mjs';
import {suggestStandard} from '../features/screens/standard-schemes.mjs';
import {planStandardUpdate} from '../features/screens/standard-update.mjs';
import {standardMeasurementRole} from '../features/screens/standard-markers.mjs';
import {placeStandardMeasurements as place} from '../features/screens/standard-measurements.mjs';

const stationId='s',projectId='p';
const units={position:'',current:'A',power:'kW',reactive:'kvar',voltage:'kV'};
const roles=Object.keys(units);
const assignment=(equipmentId,role)=>({equipmentId,role,slotId:'slot-'+role,binding:{
  pointId:equipmentId+'-'+role,nodeId:'src',unit:units[role],property:role==='position'?'state':'value',
  decimals:role==='position'?0:2,states:role==='position'?
    [{value:'1',label:'分',color:'#16803c',meaning:'open'},{value:'0',label:'合',color:'#c62828',meaning:'closed'}]:[]
}});
const forDevice=(id,selection=roles)=>selection.map(r=>assignment(id,r));
const device=(s,id)=>s.elements.find(e=>e.equipmentId===id && e.primaryRef?.role==='device');
const value=(s,id,role='current')=>s.elements.find(e=>e.equipmentId===id && standardMeasurementRole(e)===role);
const cx=e=>e.x+e.width/2;
function sample(counts=[6,6]) {
  const equipment=[];
  function add(code,category='breaker') {
    const rows=forDevice(code,category==='breaker'?roles:['position']);
    equipment.push({equipmentId:code,stationId,name:code,category,code,description:'',areaId:'',
      configurationStatus:'ready',attributeDefinitions:[],attributeValues:[],
      slots:rows.map(({slotId,role})=>({slotId,name:role,required:true,unit:units[role],
        allowedPointTypes:[role==='position'?'single_point':'analog']})),
      pointBindings:rows.map(({slotId,binding})=>({slotId,pointId:binding.pointId,bindingId:binding.pointId}))});
  }
  add('IN1');
  if (counts.length===2) {add('IN2');add('SEC');}
  for (let n=101;n<=113;n++) {add('QF'+n);add('QS'+n,'disconnector');}
  const directory={schemaVersion:1,projectId,stations:[{stationId,name:'站',code:'s',description:''}],areas:[],equipment};
  const params=counts.reduce((plan,n,i)=>resizeFeeders(plan,i,n),initialScheme(directory,stationId).plan);
  return previewStandard({directory,stationId,scene:createScene(projectId,'main','主接线'),
    plan:suggestStandard(directory,stationId,params),build:true});
}
function clearOfOtherGraphics(scene) {
  const boxes=scene.elements.map(elementBounds);
  scene.elements.forEach((e,i)=>{
    if (!e.groupId?.startsWith('std-')) return;
    const a=boxes[i];
    assert(a.left>=0 && a.top>=0 && a.right<=scene.width && a.bottom<=scene.height);
    for (const [j,b] of boxes.entries()) if (i!==j)
      assert(a.right<b.left || b.right<a.left || a.top>b.bottom || b.top>a.bottom,e.equipmentId+' · '+e.text);
  });
}

test('12 outgoing bays carry 36 displays on stable IDs with no new primary terminals or sources',()=>{
  const {scene,plan,candidate}=sample();
  const assignments=plan.sections.flatMap(s=>s.feeders.flatMap(f=>forDevice(f.breakerId,['position','current','power'])));
  const before=structuredClone(scene);
  const result=place(scene,plan,assignments.reverse()),s=result.scene;
  assert.deepEqual(scene,before);
  assert.equal(result.changes.length,36);
  assert.equal(collectBindings(s).length,36);
  assert.equal(s.elements.length,164+48);
  assert.deepEqual(validateScene(s),[]);
  assert.deepEqual(reversePrimary(s,candidate,stationId).wiring,candidate.primaryWiring);
  assert.equal(s.elements.filter(e=>e.electrical?.role==='source').length,0);
  clearOfOtherGraphics(s);
  for (const {equipmentId,role,slotId,binding} of assignments) {
    const e=value(s,equipmentId,role);
    assert.equal(e.bindingSlot.key,slotId);
    assert.deepEqual(e.binding,binding);
    if (role==='position') assert.equal(e,device(s,equipmentId));
    else {
      const group=s.elements.filter(g=>g.groupId===e.groupId);
      assert.equal(group.length,2);
      assert(group.every(g=>!g.modelRef && !g.primaryRef && g.equipmentId===equipmentId));
      assert.equal(e.x,cx(device(s,equipmentId)));
      assert(value(s,equipmentId,'power').y>value(s,equipmentId).y);
    }
  }
  assert.equal(place(s,plan,assignments).scene,s);
  assert.equal(planStandardUpdate(s,candidate,stationId,plan).scene,s);
});

test('one-column, split, asymmetric and full layouts fit incoming, tie and all four quantity rows',()=>{
  for (const counts of [[1],[1,1],[1,2],[3,1],[6,6]]) {
    const {scene,plan,candidate}=sample(counts);
    const assignments=candidate.primaryWiring.devices.flatMap(d=>forDevice(d.equipmentId,d.kind==='breaker'?roles:['position']));
    const result=place(scene,plan,assignments);
    assert.equal(result.changes.length,assignments.length);
    clearOfOtherGraphics(result.scene);
    assert.deepEqual(reversePrimary(result.scene,candidate,stationId).wiring,candidate.primaryWiring);
    assert.deepEqual(planStandardUpdate(result.scene,candidate,stationId,plan,{mode:'reflow'}).changes,[]);
  }
});

test('swapping bays translates labelled measurements with their own end node, preserving manual offsets and styles',()=>{
  const {scene,plan,candidate}=sample();
  const s=place(scene,plan,[...forDevice('QF101'),...forDevice('QF102')]).scene;
  const first=value(s,'QF101'),second=value(s,'QF102');
  const caption=s.elements.find(e=>e.kind==='text' && e.groupId===first.groupId);
  caption.text='Ia';
  first.stroke='#123456';
  first.x+=2;
  const original=structuredClone(s);
  const columns=plan.sections[0].feeders;
  [columns[0],columns[1]]=[columns[1],columns[0]];
  const next=planStandardUpdate(s,candidate,stationId,plan,{mode:'reflow'}).scene;
  assert.deepEqual(s,original);
  const delta=cx(device(s,'QF102'))-cx(device(s,'QF101'));
  assert.deepEqual(value(next,'QF101'),{...first,x:first.x+delta});
  assert.deepEqual(next.elements.find(e=>e.id===caption.id),{...caption,x:caption.x+delta});
  assert.deepEqual(value(next,'QF102'),{...second,x:second.x-delta});
  clearOfOtherGraphics(next);
  assert.deepEqual(planStandardUpdate(next,candidate,stationId,plan,{mode:'reflow'}).changes,[]);
  const moved=moveElements(next,[device(next,'QF101').id],12,4,false);
  const local=planStandardUpdate(moved,candidate,stationId,plan,{mode:'local',feederIds:['QF101']});
  assert.deepEqual(value(local.scene,'QF101'),value(next,'QF101'));
  assert.deepEqual(value(local.scene,'QF102'),value(next,'QF102'));
  const end=next.elements.find(e=>e.primaryRef?.role==='node' && e.primaryRef.nodeId===columns[0].endId);
  const movedEnd=moveElements(next,[end.id],14,-10,false);
  const restored=planStandardUpdate(movedEnd,candidate,stationId,plan,{mode:'local',feederIds:['QF102']});
  assert.deepEqual(value(restored.scene,'QF102'),value(next,'QF102'));
});

test('append a thirteenth bay and add missing readings without touching prior displays',()=>{
  const {scene,plan,candidate}=sample();
  const previous=place(scene,plan,forDevice('QF112',['position','power'])).scene;
  const expanded=previewStandard({scene:previous,directory:candidate,stationId,
    plan:suggestStandard(candidate,stationId,resizeFeeders(plan,1,7)),build:true});
  const s=place(expanded.scene,expanded.plan,[assignment('QF112','current'),...forDevice('QF113')]).scene;
  assert.deepEqual(value(s,'QF112','power'),value(previous,'QF112','power'));
  assert.equal(value(s,'QF113').x,cx(device(s,'QF113')));
  assert.equal(collectBindings(s).length,8);
  clearOfOtherGraphics(s);
  assert.deepEqual(planStandardUpdate(s,expanded.candidate,stationId,expanded.plan).changes,[]);
});

test('space search avoids manual art and fails closed on occupied or invalid intervals',()=>{
  const {scene,plan}=sample([1]),rows=forDevice('QF101');
  const {x,y}=value(place(scene,plan,rows).scene,'QF101');
  const obstacle={...createElement('text',x,y),height:30};
  scene.elements.push(obstacle);
  const r=place(scene,plan,rows);
  assert(value(r.scene,'QF101').y>y+30);
  clearOfOtherGraphics(r.scene);
  obstacle.height=800;
  assert.throws(()=>place(scene,plan,rows),/腾出空间/);
  assert.throws(()=>place(scene,plan,forDevice('QF113')),/完整接线/);
  assert.throws(()=>place(scene,plan,forDevice('QS101')),/角色/);
  assert.throws(()=>place(scene,plan,[rows[1],rows[1]]),/重复选择/);
  const wrong=structuredClone(rows[0]);
  wrong.binding.states=[];
  assert.throws(()=>place(scene,plan,[wrong]),/分合语义/);
  device(scene,'QF101').binding={...rows[0].binding,pointId:'prior'};
  assert.throws(()=>place(scene,plan,[rows[0]]),/已使用/);
});

test('new rows respect layer assignment and protected or damaged groups prevent unsafe reflow',()=>{
  const {scene,plan,candidate}=sample([2]);
  const base=addDrawingLayer(scene,'量测');
  const s=place(base,plan,forDevice('QF101'),{layers:editorLayers(base,'layer-1')}).scene;
  assert(s.elements.slice(base.elements.length).every(e=>e.drawingLayerId==='layer-1'));
  const locked=changeDrawingLayer(s,'layer-1',{locked:true});
  plan.sections[0].feeders.reverse();
  const swap=source=>planStandardUpdate(source,candidate,stationId,plan,{mode:'reflow'});
  assert.throws(()=>swap(locked),/受保护/);
  assert.throws(()=>place(changeDrawingLayer(base,'base',{hidden:true}),plan,forDevice('QF102')),/受保护/);
  const groupId=value(s,'QF101').groupId;
  s.elements.push({...createElement('text',20,30),groupId});
  assert.throws(()=>swap(s),/量测分组/);
});

test('the ordinary screen point cap is enforced against existing bindings plus pending equipment points',()=>{
  const {scene,plan}=sample([1]);
  for (let i=0;i<256;i++) scene.elements.push({...createElement('value',900,100),
    binding:{...assignment('other','power').binding,pointId:'point'+i}});
  assert.deepEqual(validateScene(scene),[]);
  assert.throws(()=>place(scene,plan,[assignment('QF101','position')]),/256/);
});

test('adding incoming quantities one at a time still keeps a single clear lane',()=>{
  const {scene,plan}=sample([1]);
  let current=scene;
  const rows=forDevice('IN1',roles.slice(1));
  for (const item of rows) current=place(current,plan,[item]).scene;
  assert.equal(new Set(rows.map(r=>value(current,'IN1',r.role).x)).size,1);
  clearOfOtherGraphics(current);
});

test('an explicitly identified primary switch remains an eligible endpoint after binding its position',()=>{
  const {scene,plan,candidate}=sample([1]);
  const s=place(scene,plan,forDevice('QF101',['position'])).scene;
  const a=device(s,'QS101'),b=device(s,'QF101');
  const wire={...createElement('wire'),...connectPorts(a,2,b,1)};
  const direct={...s,elements:[a,b,wire]};
  assert.equal(prepareDirect(direct,candidate,stationId).candidates.length,1);
  delete b.primaryRef;
  assert.equal(prepareDirect(direct,candidate,stationId).candidates.length,0);
});
