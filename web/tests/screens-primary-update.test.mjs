import assert from 'node:assert/strict';
import test from 'node:test';
import example from '../../contracts/equipment/v1/primary-wiring.example.json' with {type:'json'};
import {makePrimaryDevice,primaryKinds,stationWiring} from '../features/equipment/primary-wiring.mjs';
import {validateDirectory} from '../features/equipment/model.mjs';
import {readPendingEquipmentOperation} from '../features/equipment/pending.mjs';
import {createElement,createScene,validateScene,duplicateElements,moveElements} from '../features/screens/model.mjs';
import {planPrimaryUpdate} from '../features/screens/primary-update.mjs';
import {primaryEditError,primaryIssues} from '../features/screens/primary-references.mjs';
import {assertPrimaryVersion,savePrimaryDraft} from '../features/screens/primary-draft.mjs';
import {connectPorts} from '../features/screens/wiring.mjs';
import {serializeSelection} from '../features/screens/editing.mjs';

const fresh = () => structuredClone(example);
const projectId = example.projectId;
const plan = (directory,scene=createScene(projectId,'single','一次图')) =>
  planPrimaryUpdate(scene,directory,'station-1');
const item = (scene,id,role='device') => scene.elements.find(e =>
  e.primaryRef?.role === role && (e.equipmentId || e.primaryRef.nodeId) === id);
const wire = (scene,id,pin) => scene.elements.find(e =>
  e.primaryRef?.role === 'lead' && e.equipmentId === id && e.startAnchor.terminal === pin);

test('directory v1 remains optional and validates primary identities, station and voltage scopes',() => {
  assert.deepEqual(validateDirectory(example),[]);
  const {primaryWiring,...previous} = example;
  assert.deepEqual(validateDirectory(previous),[]);
  for (const corrupt of [
    w => w.schemaVersion = 2,w => w.extra = true,w => w.nodes[0].stationId = 'missing',
    w => w.nodes[0].name = ' ',w => w.nodes[0].voltageV = 0,w => w.nodes[0].kind = 'ground',
    w => w.nodes[0].nodeId = w.nodes[1].nodeId,w => w.devices.push(w.devices[0]),
    w => w.devices[1].kind = 'unknown',w => w.devices[1].terminals.pop(),
    w => w.devices[1].terminals[1].number = 1,w => w.devices[1].terminals[0].terminalId = 'out',
    w => w.devices[1].terminals[1].nodeId = 'bus-10',w => w.devices[1].terminals[1].name = '',
    w => w.devices[1].terminals[0].nodeId = 'bus-110',w => w.devices[1].terminals[0].nodeId = 'missing',
    w => w.devices[1].equipmentId = 'other',w => w.nodes = Array(513).fill(w.nodes[0])
  ]) {
    const d = fresh();
    corrupt(d.primaryWiring);
    assert.ok(validateDirectory(d).length,String(corrupt));
  }
  for (const kind of Object.keys(primaryKinds)) {
    const d = fresh();
    d.primaryWiring.devices = [makePrimaryDevice('t1',kind)];
    assert.deepEqual(validateDirectory(d),[],kind);
  }
  assert.equal(stationWiring(example,'absent').nodes.length,0);
});

test('every connected terminal produces exactly one real wire, stable on directory reorder and view reload',() => {
  const d = fresh(), first = plan(d);
  assert.equal(first.connected,5);
  assert.equal(first.scene.elements.length,17);
  assert.deepEqual(primaryIssues(first.scene,d),[]);
  d.primaryWiring.devices.reverse();
  for (const device of d.primaryWiring.devices) device.terminals.reverse();
  const second = plan(d,JSON.parse(JSON.stringify(first.scene)));
  assert.deepEqual(second.scene,first.scene);
  assert.equal(second.unchanged,5);
  assert.deepEqual(second.changes,[]);
});
test('a model rewire retains the target wire ID, untouched bends, custom labels, bindings and manual artwork',() => {
  const d = fresh(), source = plan(d).scene;
  const s = moveElements(source,[item(source,'m1').id],50,20,false);
  const motor = item(s,'m1');
  motor.stroke = '#a1b2c3';
  item(s,'qf1','deviceLabel').text = '手工命名';
  const q = item(s,'qf1');
  q.binding = {pointId:'p1',nodeId:'source',property:'state',unit:'',decimals:0,states:[]};
  s.elements.push(createElement('text',840,30));
  const old = wire(s,'qf1',1);
  old.stroke = '#2563eb';
  const before = structuredClone(s);
  d.primaryWiring.nodes.push({...d.primaryWiring.nodes[1],nodeId:'other',name:'备用母线'});
  d.primaryWiring.devices[1].terminals[0].nodeId = 'other';
  d.equipment[1].name = '开关新名称';
  assert(primaryIssues(s,d).some(i => i.code === 'primaryMismatch'));
  const result = plan(d,s);
  const after = wire(result.scene,'qf1',1);
  assert.equal(result.requiresReview,true);
  assert.equal(result.unchanged,4);
  assert.equal(after.id,old.id);
  assert.equal(after.stroke,old.stroke);
  assert.equal(after.primaryRef.nodeId,'other');
  assert.equal(after.endAnchor.elementId,item(result.scene,'other','node').id);
  assert.deepEqual(result.scene.elements.slice(0,s.elements.length).filter(e => e.id !== old.id),
    before.elements.filter(e => e.id !== old.id));
  assert.deepEqual(s,before);
  assert.deepEqual(primaryIssues(result.scene,d),[]);
  assert.deepEqual(plan(d,result.scene).changes,[]);
});

test('promote only the affected node to a bus, change terminal number by stable ID, and disconnect explicitly',() => {
  const d = fresh(), before = plan(d).scene;
  d.primaryWiring.nodes[2].kind = 'busbar';
  d.primaryWiring.devices[1].terminals[0].number = 2;
  d.primaryWiring.devices[1].terminals[1].number = 1;
  d.primaryWiring.devices[2].terminals[0].nodeId = '';
  const result = plan(d,before);
  assert.equal(result.connected,4);
  assert.equal(wire(result.scene,'qf1',2).id,wire(before,'qf1',1).id);
  assert(Number.isFinite(wire(result.scene,'qf1',1).endAnchor.busRatio));
  assert(!wire(result.scene,'m1',1));
  assert(result.changes.some(c => c.action === '断开'));
  assert(result.requiresReview);
});

test('retired device with hand wiring is released without stranding the manual anchor',() => {
  const d = fresh(), s = plan(d).scene;
  const old = item(s,'m1'), extra = createElement('breaker',700,200);
  const link = {...createElement('wire'),...connectPorts(old,1,extra,1)};
  s.elements.push(extra,link);
  d.primaryWiring.devices.pop();
  const result = plan(d,s);
  assert(result.requiresReview);
  const released = result.scene.elements.find(e => e.id === old.id);
  assert(!released.primaryRef && !released.equipmentId);
  assert.deepEqual(result.scene.elements.find(e => e.id === link.id),link);
  assert.deepEqual(validateScene(result.scene),[]);
  assert.equal(result.connected,4);
});

test('locked or hidden members cannot be auto-updated; untouched protected layers remain unchanged',() => {
  const d = fresh(), s = plan(d).scene;
  s.drawingLayers = [{id:'base',name:'默认层',locked:false,hidden:false},{id:'lock',name:'锁定层',locked:true,hidden:false}];
  wire(s,'qf1',1).drawingLayerId='lock';
  d.primaryWiring.devices[1].terminals[0].nodeId='';
  assert.throws(() => plan(d,s),/受保护/);
  d.primaryWiring.devices[1].terminals[0].nodeId='bus-10';
  assert.deepEqual(plan(d,s).scene,s);
});
test('reject malformed primary metadata and pin duplicates, preserve local drawing edits, detach copies',() => {
  const s = plan(fresh()).scene;
  for (const mutate of [
    e => e.primaryRef.nodeId = 'wrong',e => e.primaryRef.terminalId = '',
    e => e.primaryRef.baseText = 'x',e => e.primaryRef.schemaVersion = 2,
    e => delete e.startAnchor,e => e.primaryRef = false,e => e.equipmentId = 'm1',
    e => e.primaryRef.role = 'device'
  ]) {
    const bad = structuredClone(s);
    mutate(wire(bad,'qf1',1));
    assert(validateScene(bad).some(m => m.includes('primaryRef')));
  }
  const lead = wire(s,'qf1',1);
  const copy = {...lead,id:'clone',primaryRef:{...lead.primaryRef,terminalId:'different'}};
  assert(validateScene({...s,elements:[...s.elements,copy]}).some(m => m.includes('primaryRef')));
  const ids = [item(s,'qf1').id,lead.id];
  const copied = duplicateElements(s,ids);
  assert.deepEqual(validateScene(copied),[]);
  assert(copied.elements.slice(s.elements.length).every(e => !e.primaryRef && !e.equipmentId));
  assert(serializeSelection(s,ids).elements.every(e => !e.primaryRef && !e.equipmentId));
  assert(primaryEditError(s,{...s,elements:s.elements.map(e => e === lead ? {...lead,startAnchor:null} : e)}));
  assert.equal(primaryEditError(s,moveElements(s,[ids[0]],10,30,false)),'');
});

test('selected station does not change a second station or force full-scene replacement',() => {
  const d = fresh();
  d.stations.push({...d.stations[0],stationId:'s2',name:'西站',code:'X'});
  d.equipment.push({...d.equipment[2],equipmentId:'m2',stationId:'s2'});
  d.primaryWiring.nodes.push({nodeId:'X',name:'西站母线',stationId:'s2',kind:'busbar',voltageV:11000});
  d.primaryWiring.devices.push({equipmentId:'m2',kind:'motor',terminals:[{terminalId:'in',name:'进线',number:1,nodeId:'X'}]});
  const existing = plan(d).scene;
  const next = planPrimaryUpdate(existing,d,'s2').scene;
  assert.deepEqual(next.elements.slice(0,existing.elements.length),existing.elements);
  assert.deepEqual(validateScene(next),[]);
  assert.deepEqual(plan(d,next).scene,next);
  d.primaryWiring.devices.at(-1).terminals[0].nodeId='bus-10';
  assert.match(validateDirectory(d).join(''),/其他站/);
});

test('receipt loss and superseded readback retain the exact operation for reconciliation',async () => {
  const scope = {projectId,revisionId:'draft',actorUserId:'u'};
  const original = {...scope,revisionRowVersion:'50000000000000004',rowVersion:'8',directory:fresh()};
  const newBody = {...original,revisionRowVersion:'50000000000000005',rowVersion:'9'};
  const receipt = {revisionRowVersion:newBody.revisionRowVersion,directoryRowVersion:'9'};
  assert.throws(() => assertPrimaryVersion(original,newBody),/版本/);
  for (const mode of ['success','timeout','conflict','superseded']) {
    const store = new Map(), storage = {getItem:k => store.get(k),setItem:(k,v) => store.set(k,v),removeItem:k => store.delete(k)};
    let operation, notified;
    const client = {save:async (directory,row,revision,id) => {
      assert.equal(row,'8');assert.equal(revision,original.revisionRowVersion);
      operation = id;
      if (mode === 'timeout') throw new Error('unknown');
      if (mode === 'conflict') throw Object.assign(new Error('conflict'),{status:409});
      return receipt;
    },draft:async () => mode === 'superseded' ? original : newBody};
    const write = savePrimaryDraft(client,scope,original,original.directory.primaryWiring,new AbortController().signal,
      value => {notified=value;},storage);
    if (mode === 'success') assert.equal(await write,newBody);
    else await assert.rejects(write);
    const pending = readPendingEquipmentOperation(scope,storage);
    assert.deepEqual(notified,pending);
    if (mode === 'success' || mode === 'conflict') assert.equal(pending,null);
    else assert.equal(pending.operationId,operation);
  }
});
test('retired terminals follow station evidence; an ambiguous orphan is never removed implicitly',() => {
  const d = fresh();
  d.stations.push({...d.stations[0],stationId:'other',code:'X'});
  const first = plan(d).scene;
  d.primaryWiring.nodes.pop();
  d.primaryWiring.devices[1].terminals[1].nodeId='';
  d.primaryWiring.devices[2].terminals[0].nodeId='';
  const other = planPrimaryUpdate(first,d,'other');
  assert.deepEqual(other.scene,first);
  assert.equal(other.unresolved,0);
  const current = plan(d,first);
  assert.equal(current.connected,3);
  assert(current.requiresReview);
  d.primaryWiring.devices = [];
  d.primaryWiring.nodes = [];
  d.equipment = [];
  const ambiguous = plan(d,first);
  assert.equal(ambiguous.unresolved,17);
  assert.deepEqual(ambiguous.scene,first);
  const cleanup = planPrimaryUpdate(first,d,'station-1',undefined,true);
  assert(cleanup.requiresReview);
  assert.deepEqual(cleanup.scene.elements,[]);
});
