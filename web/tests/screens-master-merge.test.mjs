import test from 'node:test';
import assert from 'node:assert/strict';
import {createHash} from 'node:crypto';
import {createElement, createScene, validateScene} from '../features/screens/model.mjs';
import {instantiateComponent} from '../features/screens/components.mjs';
import {connectPorts} from '../features/screens/wiring.mjs';
import {syncWireAnchors} from '../features/screens/wire-anchors.mjs';
import {mergeMasterInstance} from '../features/screens/master-merge.mjs';

const element = (kind, id, x, y, layer, extra = {}) => ({...createElement(kind, x, y), id, layer, ...extra});
const slot = {key: 'breaker', property: 'state', label: '开关状态', unit: '', decimals: 0};
const binding = {nodeId: 'station', pointId: 'breaker-17', property: 'state', unit: '', decimals: 0,
  states: [{value: '0', color: '#16a34a', label: '分闸', meaning: 'open'}]};
const member = (s, id) => s.elements.find(e => e.componentRef?.memberId === id);
const byId = (s, id) => s.elements.find(e => e.id === id);

function fixture() {
  const qf = element('breaker', 'qf', 10, 0, 1, {bindingSlot: {...slot}});
  const motor = element('motor', 'motor', 0, 132, 2);
  const wire = element('wire', 'wire', 0, 0, 0, connectPorts(qf, 2, motor, 1));
  const title = element('text', 'label', 0, 210, 3, {text: '101 出线'});
  const base = {id: 'snapshot-1', master: {id: 'master', version: 1}, name: '馈线', schemaVersion: 1,
    width: 180, height: 242, resources: [], elements: [title, motor, qf, wire]};
  const next = {...structuredClone(base), id: 'snapshot-2', master: {id: 'master', version: 2}};
  const s = {...createScene('project', 'drawing', '主接线'), componentTemplates: [base, next]};
  const scene = instantiateComponent(s, base, 210.5, 100.5);
  const group = scene.elements[0].groupId;
  return {scene, group, base, next, apply: options => mergeMasterInstance(scene, group, next, options)};
}

test('three-way merge follows member IDs and group offset, keeps local captions, device identity, state mapping and slots', () => {
  const {scene, next, base, group, apply} = fixture();
  const live = member(scene, 'qf');
  Object.assign(live, {equipmentId: 'device-7', placementStatus: 'manual', linkScreenId: 'device-overview',
    binding, statusBindings: {alarm: binding}, bindingSlot: {...slot, label: '107 开关状态'}, stroke: '#ff0000'});
  member(scene, 'label').text = '107 出线';
  member(scene, 'motor').x += 5;
  scene.elements = syncWireAnchors(scene).elements;
  Object.assign(byId(next, 'qf'), {stroke: '#00ff00', fill: '#dddddd', width: 54});
  Object.assign(byId(next, 'label'), {text: '101 新出线', y: 222});
  next.elements = syncWireAnchors(next).elements.reverse();
  const before = structuredClone(scene);
  const {scene: updated, changes} = apply();
  assert.deepEqual(scene, before);
  assert.deepEqual(validateScene(updated), []);
  assert.deepEqual(member(updated, 'qf'), {...live, fill: '#dddddd', width: 54,
    componentRef: {templateId: next.id, memberId: 'qf'}});
  assert.equal(member(updated, 'label').y, 322.5);
  assert.equal(member(updated, 'label').text, '107 出线');
  assert.equal(member(updated, 'motor').x, 215.5);
  assert.equal(member(updated, 'wire').startAnchor.elementId, live.id);
  assert.ok(changes.some(c => c.field === 'text' && c.kept && c.before === '107 出线' && c.after === '101 新出线'));
  assert.ok(changes.some(c => c.field === 'width' && !c.kept && c.before === 44 && c.after === 54));
  assert.ok(changes.every(c => !['binding', 'equipmentId', 'statusBindings', 'linkScreenId'].includes(c.field)));
  const preview = mergeMasterInstance(scene, group, base, {editableIds: new Set()});
  assert.strictEqual(preview.scene, scene);
  assert.ok(preview.changes.length && preview.changes.every(c => c.kept));
  assert.throws(() => mergeMasterInstance(updated, group, base), /更高版本/);
});

test('new members get independent IDs, correct order, local layers and mapped anchors while removed local members stay missing', () => {
  const {scene, next, apply} = fixture();
  scene.elements = scene.elements.filter(e => e.componentRef.memberId !== 'label');
  scene.drawingLayers = [{id: 'base', name: '基础', hidden: false, locked: false},
    {id: 'bay', name: '间隔', hidden: false, locked: false}];
  for (const item of scene.elements) item.drawingLayerId = 'bay';
  const node = element('junction', 'tap', 27, -55, 4);
  next.elements.push(element('rectangle', 'backdrop', 0, 0, -2), node,
    element('wire', 'branch', 0, 0, 3, connectPorts(byId(next, 'qf'), 1, node, 1)));
  const {scene: updated, changes} = apply();
  assert.deepEqual(validateScene(updated), []);
  assert.equal(updated.elements[0].componentRef.memberId, 'backdrop');
  assert.equal(member(updated, 'label'), undefined);
  assert.ok(changes.some(c => c.field === 'removed' && c.kept));
  assert.ok(changes.filter(c => c.field === 'added' && !c.kept).length === 3);
  assert.equal(member(updated, 'tap').x, 237.5);
  assert.equal(member(updated, 'branch').drawingLayerId, 'bay');
  assert.equal(member(updated, 'branch').endAnchor.elementId, member(updated, 'tap').id);
  assert.equal(member(updated, 'branch').startAnchor.elementId, member(updated, 'qf').id);
});

test('safe removals leave local additions untouched, while local edits, data and external connections block removal', () => {
  const {scene, next, apply} = fixture();
  const label = member(scene, 'label');
  const extra = {...label, id: 'local'};
  delete extra.componentRef;
  scene.elements.push(extra);
  next.elements = next.elements.filter(e => e.id !== 'label');
  const result = apply();
  assert.deepEqual(validateScene(result.scene), []);
  assert.equal(member(result.scene, 'label'), undefined);
  assert.deepEqual(byId(result.scene, 'local'), extra);
  assert.ok(result.changes.some(c => c.field === 'removed' && !c.kept));
  assert.ok(result.changes.some(c => c.field === 'added' && c.kept));
  label.binding = binding;
  assert.throws(apply, /绑定/);
  delete label.binding;
  label.text = '现场编号';
  assert.throws(apply, /本地改动/);
  label.text = '101 出线';
  next.elements = next.elements.filter(e => !['qf','wire'].includes(e.id));
  assert.throws(apply, /绑定/);
});

test('adjacent wires follow anchors without changing references, locked wires or other groups', () => {
  const {scene, base, next, group, apply} = fixture();
  const bus = element('busbar', 'bus', 10, 20, 0);
  const incoming = element('wire', 'incoming', 0, 0, 1, connectPorts(bus, .5, member(scene, 'qf'), 1));
  scene.elements.push(incoming, bus);
  byId(next, 'qf').x += 10;
  next.elements = syncWireAnchors(next).elements;
  const result = apply();
  assert.deepEqual(validateScene(result.scene), []);
  assert.notDeepEqual(byId(result.scene, 'incoming').points, incoming.points);
  assert.deepEqual(byId(result.scene, 'incoming').startAnchor, incoming.startAnchor);
  assert.ok(result.changes.some(c => c.field === 'externalWire'));
  assert.throws(() => apply({editableIds: new Set(scene.elements.filter(e => e.groupId === group).map(e => e.id))}), /图层/);
  incoming.groupId = 'other-group';
  assert.throws(apply, /其他组/);
  delete incoming.groupId;
  scene.drawingLayers = [{id: 'base', name: '基础', hidden: false, locked: false},
    {id: 'locked', name: '母线', hidden: false, locked: true}];
  incoming.drawingLayerId = 'locked';
  assert.throws(apply, /锁定/);
  delete incoming.drawingLayerId;
  delete member(scene, 'qf').bindingSlot;
  delete byId(base, 'qf').bindingSlot;
  next.elements = next.elements.filter(e => !['wire', 'qf'].includes(e.id));
  assert.deepEqual(validateScene(scene), []);
  assert.throws(apply, /丢失已有接线/);
});

test('incompatible settings, snapshot mismatch, off-canvas results and protected groups reject without edits', () => {
  const {scene, next, apply, group} = fixture();
  assert.throws(() => mergeMasterInstance(scene, group, {...next, name: '重复版本'}), /母版/);
  assert.throws(() => mergeMasterInstance(scene, 'missing', next), /母版/);
  assert.throws(() => apply({editableIds: new Set()}), /图层/);
  byId(next, 'qf').bindingSlot.property = 'value';
  assert.throws(apply, /槽/);
  byId(next, 'qf').bindingSlot.property = 'state';
  byId(next, 'qf').kind = 'disconnector';
  assert.throws(apply, /类型/);
  byId(next, 'qf').kind = 'breaker';
  byId(next, 'label').x = 1100;
  assert.throws(apply, /画布/);
  member(scene, 'label').x += 15;
  member(scene, 'motor').x += 27;
  assert.throws(apply, /位移/);
  scene.drawingLayers = [{id: 'base', name: '基础', hidden: true, locked: false}];
  assert.throws(apply, /隐藏/);
});

test('image identity follows bytes across resource namespaces and preserves local replacements', () => {
  const image = (id, color) => {
    const data = Buffer.from([
      'iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAIAAACQd1PeAAAADElEQVR4nGP4z8AAAAMBAQDJ/pLvAAAAAElFTkSuQmCC',
      'iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAIAAACQd1PeAAAADElEQVR4nGNg+M8AAAICAQB7CYF4AAAAAElFTkSuQmCC',
      'iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAIAAACQd1PeAAAADElEQVR4nGNgYPgPAAEDAQAIicLsAAAAAElFTkSuQmCC',
    ][color - 1], 'base64');
    return {id, mediaType: 'image/png', sha256: createHash('sha256').update(data).digest('hex'), dataBase64: data.toString('base64')};
  };
  const {scene, base, next, apply} = fixture();
  base.resources.push(image('asset', 1));
  next.resources.push(image('asset', 2));
  scene.resources.push(image('live', 1), image('asset', 3));
  base.elements.push(element('image', 'picture', 0, 250, 10, {resourceId: 'asset'}));
  next.elements.push(structuredClone(byId(base, 'picture')));
  scene.elements.push({...byId(base, 'picture'), resourceId: 'live', x: 210.5, y: 350.5, groupId: scene.elements[0].groupId,
    componentRef: {memberId: 'picture', templateId: base.id}});
  const updated = apply().scene;
  assert.deepEqual(validateScene(updated), []);
  const id = member(updated, 'picture').resourceId;
  assert.notEqual(id, 'asset');
  assert.equal(updated.resources.find(r => r.id === id).dataBase64, next.resources[0].dataBase64);
  member(scene, 'picture').resourceId = 'asset';
  const preserved = apply();
  assert.equal(member(preserved.scene, 'picture').resourceId, 'asset');
  assert.ok(preserved.changes.some(c => c.field === 'resourceId' && c.kept));
  assert.equal(preserved.scene.resources.length, 2);
});

test('new wires cannot occupy a pin already used by an external lead, or attach to a locally removed member', () => {
  const {scene, next, apply} = fixture();
  const bus = element('busbar', 'bus', 10, 20, 0);
  scene.elements.push(bus, element('wire', 'incoming', 0, 0, 1, connectPorts(bus, .5, member(scene, 'qf'), 1)));
  const node = element('junction', 'tap', 27, -55, 4);
  next.elements.push(node, element('wire', 'branch', 0, 0, 5, connectPorts(byId(next, 'qf'), 1, node, 1)));
  assert.throws(apply, /共用设备端子/);
  scene.elements = scene.elements.filter(e => !['qf', 'wire'].includes(e.componentRef?.memberId) && e.id !== 'incoming');
  assert.throws(apply, /目标成员已在实例中删除/);
});

test('an external bus tap on a member wire remains attached at its local ratio when another member moves', () => {
  const {scene, next, base, apply} = fixture();
  const bus = element('busbar', 'bus', 10, 20, 0);
  const lead = element('wire', 'incoming', 0, 0, 1, connectPorts(bus, .5, member(scene, 'qf'), 1));
  lead.groupId = scene.elements[0].groupId;
  lead.componentRef = {templateId: base.id, memberId: 'lead'};
  scene.elements.push(bus, lead);
  for (const t of [base, next]) t.elements.push(element('wire', 'lead', 32, -75, 4, {width: 1, height: 75,
    points: [{x: 0, y: 0}, {x: 0, y: 75}], endAnchor: {elementId: 'qf', terminal: 1}}));
  byId(next, 'qf').x += 10;
  next.elements = syncWireAnchors(next).elements;
  assert.deepEqual(validateScene(scene), []);
  const {scene: updated, changes} = apply();
  assert.deepEqual(validateScene(updated), []);
  assert.deepEqual(member(updated, 'lead').startAnchor, lead.startAnchor);
  assert.notDeepEqual(member(updated, 'lead').points, lead.points);
  assert.equal(changes.filter(c => c.memberId === 'lead' && c.field === 'points').length, 1);
  assert.ok(changes.some(c => c.field === 'startAnchor' && c.kept));
});
