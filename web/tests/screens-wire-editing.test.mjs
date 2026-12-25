import test from 'node:test';
import assert from 'node:assert/strict';
import {createElement,createScene,deleteElements,moveElements,validateScene} from '../features/screens/model.mjs';
import {editorLayers,changeDrawingLayer} from '../features/screens/drawing-layers.mjs';
import {connectPorts,inspectWiring,wirePath} from '../features/screens/wiring.mjs';
import {checkWireEdit,routeMovedEnds,routeSelection,segmentAt,wireDropTarget} from '../features/screens/wire-editing.mjs';
import {replaceDevice,replacementKinds,splitWire} from '../features/screens/wire-operations.mjs';
import {captureComponent,instantiateComponent} from '../features/screens/components.mjs';
import {arrayCopy,defaultArrayOptions} from '../features/screens/array-copy.mjs';

const sceneWith = (...elements) => ({...createScene('p','s','线段测试'),elements});
const at = (x,y) => ({x,y});
const wire = (a,b) => ({...createElement('wire'), ...wirePath(a,b)});
const joined = (a,b) => ({...createElement('wire'), ...connectPorts(a,1,b,1)});

test('palette drops project on a specific segment, never connect two crossing wires', () => {
  const a = wire(at(320,110),at(140,300)), b = wire(at(10,220),at(480,220));
  const scene = sceneWith(a,b);
  const hit = segmentAt(a,at(144,205));
  assert.equal(hit.id,a.id);
  assert.equal(hit.segment,1);
  assert.equal(hit.ratio,.5);
  assert.equal(hit.distance,4);
  assert.equal(wireDropTarget(scene,at(146,205),5),undefined);
  assert.throws(() => wireDropTarget(scene,at(140,220),6),/多条线/);
  assert.equal(wireDropTarget(scene,at(140,205),6).id,a.id);
  assert.equal(segmentAt({...a,rotation:90},at(140,200)),null);
  assert.equal(inspectWiring(scene).plain.length,2);
});

test('junction T1 supports independent branches after movement, branch deletion and component reuse', () => {
  const source = wire(at(60,260),at(560,260));
  const result = splitWire(sceneWith(source),source.id,{kind:'junction',segment:0,ratio:.5});
  const node = result.scene.elements.find(e => e.id === result.deviceId);
  const motor = createElement('motor',278,470), lead = joined(node,motor);
  const branched = sceneWith(...result.scene.elements,motor,lead);
  const moved = moveElements(branched,[node.id],60,40,false);
  assert.deepEqual(validateScene(moved),[]);
  const inspection = inspectWiring(moved);
  assert.equal(inspection.junctions.get(node.id).length,3);
  assert.deepEqual(inspection.issues.map(i=>i.message),['起点悬空','终点悬空']);
  const reduced = deleteElements(moved,[lead.id]);
  assert.equal(inspectWiring(reduced).junctions.get(node.id).length,2);
  assert.deepEqual(reduced.elements,moved.elements.filter(e=>e.id!==lead.id));
  const one = deleteElements(reduced,[source.id]);
  assert.ok(inspectWiring(one).issues.some(issue=>issue.message.includes('只连了一条线')));
  const template = captureComponent(moved,moved.elements.map(e=>e.id),'支路');
  const inserted = instantiateComponent(sceneWith(),template,50,20);
  assert.deepEqual(validateScene(inserted),[]);
  const copy = inspectWiring(inserted);
  assert.equal(copy.junctions.size,1);
  assert.ok(!copy.junctions.has(node.id));
  assert.equal([...copy.junctions.values()][0].length,3);
});

test('routing a selection is atomic if a later line fails, a layer is protected, or the job is cancelled', async () => {
  const a = wire(at(30,240),at(520,240)), b = wire(at(240,240),at(550,200));
  const box = createElement('breaker',220,210);
  const original = sceneWith(a,b,box);
  const before = structuredClone(original);
  const layers = editorLayers(original);
  await assert.rejects(routeSelection(original,[a.id,b.id],layers,{}),/线 2/);
  await assert.rejects(routeSelection(original,[a.id],layers,{},AbortSignal.abort()),{name:'AbortError'});
  assert.deepEqual(original,before);
  const result = await routeSelection(original,[a.id],layers,{});
  assert.equal(result.changed,1);
  assert.deepEqual(result.scene.elements.slice(1),original.elements.slice(1));
  assert.deepEqual(validateScene(result.scene),[]);
  const locked = changeDrawingLayer(original,'base',{locked:true});
  await assert.rejects(routeSelection(locked,[a.id],editorLayers(locked),{}),/保护/);
});

test('routing after a drag updates moved endpoints only and rejects protected side effects', () => {
  const scene = createScene('p','s','模板','feeder');
  const bus = scene.elements.find(e=>e.kind==='busbar');
  const blocked = moveElements(scene,[bus.id],0,-10,false);
  assert.throws(()=>routeMovedEnds(scene,blocked,editorLayers(scene)),/遮挡/);
  const moved = moveElements(scene,[bus.id],0,10,false);
  const routed = routeMovedEnds(scene,moved,editorLayers(scene));
  assert.deepEqual(validateScene(routed),[]);
  assert.deepEqual(routed.elements.filter(e=>e.kind==='wire').slice(1),scene.elements.filter(e=>e.kind==='wire').slice(1));
  const isolated = editorLayers(scene,'base','base');
  assert.throws(()=>checkWireEdit(scene,routed,isolated),/受保护/);
});

test('all compatible breaker changes in a 12-feeder drawing reverse without changing any other bay', () => {
  const source = createScene('p','s','间隔','feeder');
  const ids = source.elements.filter(e=>e.groupId).map(e=>e.id);
  const result = arrayCopy(source,ids,{...defaultArrayOptions(source,ids),total:12,reconnectBus:true});
  const breaker = result.scene.elements.find(e=>e.kind==='breaker');
  for (const kind of replacementKinds(breaker)) {
    const next = replaceDevice(result.scene,breaker.id,kind);
    assert.deepEqual(validateScene(next),[]);
    assert.deepEqual(inspectWiring(next).issues,[]);
    assert.deepEqual(replaceDevice(next,breaker.id,breaker.kind),result.scene);
  }
});
