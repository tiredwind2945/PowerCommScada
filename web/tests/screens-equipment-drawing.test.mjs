import assert from 'node:assert/strict';
import test from 'node:test';
import {createElement, createScene, validateScene, displayState, duplicateElements} from '../features/screens/model.mjs';
import {auditEquipment} from '../features/screens/equipment-audit.mjs';
import {categorySymbol, planDrawing, previewDrawing, linkDrawing} from '../features/screens/equipment-drawing.mjs';
import {captureComponent} from '../features/screens/components.mjs';
import {serializeSelection} from '../features/screens/editing.mjs';
import {connectPorts} from '../features/screens/wiring.mjs';

const blank = () => createScene('P','screen','设备图');
const catalog = ids => ({
  projectId:'P',stations:[{stationId:'s',name:'测试站'}],
  areas:[{areaId:'v',stationId:'s',parentAreaId:'',name:'110 kV'},{areaId:'b',stationId:'s',parentAreaId:'v',name:'主变间隔'}],
  equipment:ids.map(id => ({equipmentId:id,stationId:'s',areaId:'b',name:'设备 '+id,category:'breaker',code:id,
    slots:[{slotId:'A',name:'开关位置',allowedPointTypes:['double_point'],unit:'',required:true}],
    pointBindings:[{bindingId:id,pointId:id,slotId:'A'}]}))
});
const member = (s,role,id='a') => s.elements.find(e => e.equipmentId === id && e.modelRef.role === role);
function plan(scene,directory,scope=directory.equipment.map(d => d.equipmentId),columns=3) {
  const points = new Map(directory.equipment.flatMap(d => d.pointBindings.map(({pointId}) =>
    [pointId,{pointId,nodes:['n'],type:'double_point',unit:''}])));
  const ids = new Set(scope);
  return planDrawing(scene,directory,ids,auditEquipment(scene,directory,points,ids).slots,{columns});
}
function generate(directory=catalog(['a']),scene=blank()) {
  return previewDrawing(scene,plan(scene,directory));
}

test('model cards use explicit station hierarchy, stable local slot IDs, and raw state readings',() => {
  const d = catalog(['a','b']);
  const scene = generate(d);
  assert.deepEqual(validateScene(scene),[]);
  assert.match(member(scene,'subtitle').text,/测试站 .*110 kV .*主变间隔/);
  assert.equal(member(scene,'slotValue','b').binding.pointId,'b');
  assert.equal(member(scene,'symbol').kind,'breaker');
  assert(!member(scene,'symbol').binding);
  assert(!scene.elements.some(e => e.kind === 'wire'));
  const state = {availability:'current',point:{quality:{validity:'good',freshness:'fresh'},value:{kind:'doublePoint',value:'on'}}};
  assert.equal(displayState(member(scene,'slotValue'),state).text,'on');
  assert.equal(categorySymbol('aux.fan.v2'),'scFan');
  assert.equal(categorySymbol('custom'),'rectangle');
  assert.deepEqual(plan(scene,d),[]);
  assert.deepEqual(plan(JSON.parse(JSON.stringify(scene)),d),[]);
});

test('closed provenance rejects unknown roles, wrong kinds, bad baselines and missing references',() => {
  for (const modify of [
    e => delete e.modelRef.slotId,e => e.modelRef.slotId = ' ',e => e.modelRef.role = 'title',
    e => delete e.equipmentId,e => e.modelRef.baseline = 'ABC',e => e.modelRef.extra = true,
    e => e.modelRef.schemaVersion = 2,e => e.modelRef = null,e => e.modelRef.role = 'prototype'
  ]) {
    const s = generate();
    modify(member(s,'slotValue'));
    assert.ok(validateScene(s).length);
  }
  const s = generate();
  member(s,'title').modelRef.slotId = 'A';
  assert.ok(validateScene(s).length);
});

test('a manual title survives a rename, reordered JSON keys and slot order preserve identity',() => {
  const d = catalog(['a']), s = generate(d), device = d.equipment[0];
  const title = member(s,'title'), value = member(s,'slotValue');
  title.text = '自定义';
  value.binding = Object.fromEntries(Object.entries(value.binding).reverse());
  value.stroke = '#998877';
  value.x += 2;
  device.name = '新设备名';
  device.pointBindings[0].pointId = 'new';
  device.slots[0].name = '位置双点';
  device.slots.unshift({...device.slots[0],slotId:'B',name:'告警'});
  const before = structuredClone(s), changes = plan(s,d);
  assert.deepEqual(changes.filter(c => c.confirm).map(c => c.action),['冲突']);
  const safe = previewDrawing(s,changes.filter(c => !c.confirm));
  assert.deepEqual(member(safe,'title'),title);
  const next = member(safe,'slotValue');
  assert.deepEqual([next.x,next.id,next.stroke,next.binding.pointId],[value.x,value.id,value.stroke,'new']);
  assert.equal(safe.elements.length,s.elements.length+2);
  assert.deepEqual(s,before);
  const resolved = previewDrawing(s,changes);
  assert.equal(member(resolved,'title').text,device.name);
  assert.deepEqual(plan(resolved,d),[]);
});
test('manual binding and lost point require explicit confirmation, deleting a slot never erases the device',() => {
  const d = catalog(['a']), s = generate(d), device = d.equipment[0];
  member(s,'slotValue').binding.nodeId = 'other';
  assert.equal(plan(s,d)[0].action,'冲突');
  assert.equal(plan(s,d)[0].confirm,true);
  member(s,'slotValue').binding.nodeId = 'n';
  device.pointBindings.length = 0;
  assert.equal(plan(s,d)[0].action,'复核');
  device.slots.length = 0;
  const [drop] = plan(s,d);
  assert.equal(drop.action,'移除');
  assert.equal(drop.confirm,true);
  const next = previewDrawing(s,[drop]);
  assert.equal(next.elements.length,4);
  assert.deepEqual(member(next,'symbol'),member(s,'symbol'));
});

test('a connected device with changed category cannot lose its terminals; a retired one can be detached',() => {
  const d = catalog(['a']), s = generate(d), device = member(s,'symbol');
  const to = createElement('breaker',600,180);
  const wire = {...createElement('wire'),...connectPorts(device,1,to,1)};
  s.elements.push(to,wire);
  d.equipment[0].category = 'transformer';
  const [change] = plan(s,d);
  assert(change.blocked);
  assert.deepEqual(previewDrawing(s,[change]),s);
  const [detach] = plan(s,catalog([]),['a']);
  assert(detach.confirm);
  assert.equal(detach.action,'解除关联');
  const next = previewDrawing(s,[detach]);
  assert.deepEqual(next.elements.at(-1),wire);
  assert.equal(next.elements.length,s.elements.length);
  assert.equal(next.elements.find(e => e.kind === 'value').binding.pointId,'a');
  assert(!next.elements.some(e => e.equipmentId || e.modelRef));
});

test('an unselected device, manual equipment and a protected group are never overwritten',() => {
  const s = generate(catalog(['a','b'])), d = catalog(['b']);
  assert.deepEqual(plan(s,d,['b']),[]);
  const manual = {...createElement('transformer'),equipmentId:'b'};
  const [skip] = plan({...blank(),elements:[manual]},d);
  assert(skip.blocked);
  s.drawingLayers = [{id:'base',name:'默认层',locked:false,hidden:false},{id:'frozen',name:'已锁定',locked:true,hidden:false}];
  member(s,'title','b').drawingLayerId = 'frozen';
  d.equipment[0].name = '改变';
  assert(plan(s,d)[0].blocked);
});

test('placement avoids existing drawings and uses vacated space only after explicit removal',() => {
  const s = blank(), obstacle = {...createElement('rectangle',2,0),width:386,height:180};
  s.elements.push(obstacle);
  const d = catalog(['a','b','c']);
  const first = generate(d,s);
  assert.ok(member(first,'frame').x >= 390);
  const replace = catalog(['b','c','d']);
  const changes = plan(first,replace,['a','b','c','d']);
  const next = previewDrawing(first,changes);
  assert.equal(member(first,'frame').x,member(next,'frame','d').x);
  assert.deepEqual(next.elements[0],obstacle);
  assert.equal(member(next,'frame','b').x,member(first,'frame','b').x);
  assert.deepEqual(plan(next,replace),[]);
});

test('copies and templates have no duplicate model targets or inherited ownership',() => {
  const scene = generate(), ids = [scene.elements[0].id];
  const snippet = serializeSelection(scene,ids);
  const component = captureComponent(scene,ids,'模板');
  const copies = duplicateElements(scene,ids).elements.slice(scene.elements.length);
  for (const elements of [copies,snippet.elements,component.elements]) {
    assert.equal(elements.length,scene.elements.length);
    assert(!elements.some(e => e.modelRef || e.equipmentId));
  }
  assert(!snippet.elements.some(e => e.binding));
});

test('rejects wrong project and oversize scopes, and checks point capacity after selection',() => {
  assert.throws(() => planDrawing(blank(),{projectId:'wrong'},new Set(),new Map()),/同一工程/);
  assert.throws(() => plan(blank(),catalog(Array.from({length:334},(_,i) => 'eq'+i))),/2000/);
  const s = blank(), d = catalog(Array.from({length:257},(_,i) => 'eq'+i));
  const changes = plan(s,d,undefined,8);
  assert.throws(() => previewDrawing(s,changes),/256/);
  assert.equal(previewDrawing(s,changes.slice(0,5)).elements.length,30);
});
test('explicit association can enroll legacy artwork, check its bindings and release a whole generated device',() => {
  const source = blank(), d = catalog(['a','b']);
  const e = {...createElement('value'),binding:member(generate(),'slotValue').binding};
  source.elements.push(e);
  assert.throws(() => linkDrawing(source,[e.id],d.equipment[1]),/未被该设备/);
  const linked = linkDrawing(source,[e.id],d.equipment[0]);
  assert.equal(linked.elements[0].equipmentId,'a');
  assert.deepEqual(linkDrawing(linked,[e.id],null),source);
  const card = generate(d), id = member(card,'symbol').id;
  const result = linkDrawing(card,[id],null);
  assert.equal(result.elements.filter(e => e.equipmentId).length,6);
  assert.deepEqual(result.elements.filter(e => !e.equipmentId).map(e => e.id),card.elements.slice(0,6).map(e => e.id));
});
