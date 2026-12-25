import assert from 'node:assert/strict';
import test from 'node:test';
import singleLine from '../../contracts/screens/v1/examples/primary-wiring.scene.json' with {type:'json'};
import directory from '../../contracts/equipment/v1/primary-wiring.example.json' with {type:'json'};
import {commit,createHistory,deleteElements,redo,undo,validateScene} from '../features/screens/model.mjs';
import {primaryEditError,primaryIssues,primaryLeadTargets,retargetPrimaryLead} from '../features/screens/primary-references.mjs';
import {anchorPosition} from '../features/screens/wire-anchors.mjs';
import {wireEndPosition} from '../features/screens/wiring.mjs';
import {routeMovedEnds} from '../features/screens/wire-editing.mjs';
import {addDrawingLayer,assignLayer,changeDrawingLayer,editorLayers} from '../features/screens/drawing-layers.mjs';

const item = (scene,id) => scene.elements.find(e => e.id === id);
const lead = 'lead-qf1-in';
const bus = 'bus-2';
function withSecondBus() {
  const scene = structuredClone(singleLine);
  scene.elements.push({...item(scene,'node-bus-10'),id:bus,groupId:'group-2',x:250,y:240,
    primaryRef:{schemaVersion:1,role:'node',nodeId:'second'}});
  return scene;
}

test('a primary lead can be dragged to a precise tap without changing any other element or its source',() => {
  const scene = withSecondBus();
  const old = item(scene,lead);
  old.stroke = '#2563eb';
  const snapshot = structuredClone(scene);
  const tap = {elementId:bus,busRatio:.73};
  const next = retargetPrimaryLead(scene,lead,tap);
  const moved = item(next,lead);
  assert.deepEqual(validateScene(next),[]);
  assert.deepEqual(scene,snapshot);
  assert(next.elements.every((e,i) => e.id === lead || e === scene.elements[i]));
  assert.deepEqual(moved.startAnchor,old.startAnchor);
  assert.deepEqual(moved.primaryRef,{...old.primaryRef,nodeId:'second'});
  assert.equal(moved.equipmentId,old.equipmentId);
  assert.equal(moved.stroke,old.stroke);
  assert.deepEqual(moved.endAnchor,tap);
  assert.deepEqual(wireEndPosition(moved,'endAnchor'),anchorPosition(item(next,bus),tap));
  assert(primaryEditError(scene,next),'ordinary edits still cannot switch destinations');
  const forged = {...scene,elements:scene.elements.map(e => e === old ? {...e,primaryRef:moved.primaryRef} : e)};
  assert(primaryEditError(scene,forged),'a metadata-only change does not reassign an endpoint');
  const routed = routeMovedEnds(scene,next,editorLayers(scene));
  assert.deepEqual(item(routed,lead).endAnchor,tap);
  assert.deepEqual(item(routed,lead).primaryRef,moved.primaryRef);
  assert.deepEqual(validateScene(routed),[]);
  assert(primaryIssues(next,directory).some(i => i.code === 'primaryMismatch' && i.elementId === lead));
  const history = commit(createHistory(scene),next,'改接一次引线');
  assert.deepEqual(undo(history).present,snapshot);
  assert.deepEqual(redo(undo(history)).present,next);
  const changedTap = retargetPrimaryLead(next,lead,{elementId:bus,busRatio:.5});
  assert.equal(primaryEditError(next,changedTap),'');
  assert.equal(item(changedTap,lead).primaryRef.nodeId,'second');
  assert.equal(retargetPrimaryLead(changedTap,lead,bus),changedTap);
});

test('inspector chooses the nearest point on a rotated bus or junction T1 and changing back keeps identities',() => {
  const scene = withSecondBus();
  item(scene,bus).rotation = 90;
  const moved = retargetPrimaryLead(scene,lead,bus);
  assert.deepEqual(validateScene(moved),[]);
  assert.deepEqual(item(moved,lead).endAnchor,{elementId:bus,busRatio:1});
  const changed = retargetPrimaryLead(moved,'lead-m1-in','node-bus-10');
  assert.deepEqual(item(changed,'lead-m1-in').endAnchor,{elementId:'node-bus-10',busRatio:.5});
  const restored = retargetPrimaryLead(changed,'lead-m1-in','node-motor-in');
  assert.deepEqual(item(restored,'lead-m1-in'),item(scene,'lead-m1-in'));
  assert.deepEqual(validateScene(restored),[]);
  const disconnected = deleteElements(restored,['lead-m1-in']);
  assert.deepEqual(validateScene(disconnected),[]);
  assert(primaryIssues(disconnected,directory).some(i => i.code === 'missingLead' && i.equipmentId === 'm1'));
});

test('only a single explicit managed node is accepted, with no short circuit or mismatched peer voltage',() => {
  const scene = withSecondBus();
  const plain = {...item(scene,bus),id:'manual'};
  delete plain.primaryRef;
  scene.elements.push(plain);
  const choices = primaryLeadTargets(scene,lead);
  assert(!choices.some(t => t.node.id === plain.id));
  assert.match(choices.find(t => t.node.id === 'node-bus-110').reason,/电压/);
  assert.match(choices.find(t => t.node.id === 'node-motor-in').reason,/短接/);
  assert.equal(choices.find(t => t.node.id === bus).reason,'');
  for (const destination of [null,undefined,{ambiguous:true},'manual','device-qf1','unknown',
    {elementId:bus,terminal:1},{elementId:bus,busRatio:-1},{elementId:bus,busRatio:.5,terminal:1},
    {elementId:'node-bus-110',busRatio:.5},{elementId:'node-motor-in',terminal:1}])
    assert.throws(() => retargetPrimaryLead(scene,lead,destination));
  assert.throws(() => retargetPrimaryLead(scene,'device-qf1',bus));
  assert.deepEqual(validateScene(retargetPrimaryLead(scene,'lead-t1-low',bus)),[]);
  assert.throws(() => retargetPrimaryLead(scene,'lead-t1-low','node-bus-110'),/短接/);
});

test('a protected lead, device, current or proposed node prevents rewiring, including isolated layers',() => {
  for (const id of [lead,'device-qf1','node-bus-10',bus]) {
    const scene = assignLayer(addDrawingLayer(withSecondBus(),'保护层'),[id],'layer-1');
    const hidden = changeDrawingLayer(scene,'layer-1',{hidden:true});
    const locked = changeDrawingLayer(scene,'layer-1',{locked:true});
    assert.throws(() => retargetPrimaryLead(hidden,lead,bus),/解锁/);
    assert.throws(() => retargetPrimaryLead(locked,lead,bus),/解锁/);
    assert.throws(() => retargetPrimaryLead(scene,lead,bus,editorLayers(scene,'base','base')),/解锁/);
    if (id === bus) assert(!primaryLeadTargets(hidden,lead).some(t => t.node.id === bus));
    assert(primaryLeadTargets(locked,lead).find(t => t.node.id === bus).reason);
  }
});
