import assert from 'node:assert/strict';
import test from 'node:test';
import {createScene, createElement, validateScene} from '../features/screens/model.mjs';
import {instantiateComponent, builtInComponents} from '../features/screens/components.mjs';
import {fromSelection, fromTemplate, saveSnapshot, includeSnapshot, snapshotChanges, deleteMaster, detachInstance,
  masterHeads, removeHistoricSnapshot} from '../features/screens/master-library.mjs';
import {reviewInstances, applyUpgradePlan, readDraftRecords} from '../features/screens/master-updates.mjs';
import {readScreenBatch, saveScreenBatch, reconcileScreenBatch} from '../features/screens/batch-save.mjs';

const drawing = id => createScene('p', id, id);
function fixture() {
  const s = createScene('p','source','南站','feeder');
  const device = s.elements.find(e => e.kind === 'breaker');
  device.binding = {property:'state', unit:'', decimals:0, pointId:'south',nodeId:'node',states:[]};
  device.equipmentId = 'local-device';
  device.linkScreenId = 'detail';
  device.statusBindings = {alarm:{...device.binding,pointId:'warning'}};
  const v1 = saveSnapshot(s, fromSelection(s,[device.id])), [base] = masterHeads(v1);
  const author = fromTemplate(base);
  author.draft = structuredClone(author.draft);
  author.draft.elements.find(e => e.kind === 'motor').stroke = '#114477';
  const v2 = saveSnapshot(v1, author), [target] = masterHeads(v2);
  const station = id => instantiateComponent(includeSnapshot(drawing(id),base),base, 100, 45);
  return {v1,v2,base,target,device,station};
}

test('capture strips actual identities, keeps an external bus tap only on the source, and records revisions independently', () => {
  const {v1,v2,base,target,device} = fixture();
  assert.deepEqual(validateScene(v2),[]);
  assert.ok(v1.elements.some(e => e.startAnchor?.busRatio));
  assert.ok(base.elements.every(e => !e.componentRef && !e.groupId && !e.startAnchor?.busRatio && !e.linkScreenId
    && !e.equipmentId && !e.binding && !e.statusBindings));
  assert.deepEqual(target.master, {id:base.master.id, version:2});
  assert.deepEqual(snapshotChanges(base,target).map(c => c.field), ['stroke']);
  assert.deepEqual(v1.elements,v2.elements);
  assert.throws(() => saveSnapshot(v1, fromTemplate(base)), /没有变化/);
  assert.throws(() => saveSnapshot(v2, fromTemplate(base)), /已变化/);
  assert.throws(() => fromSelection(v2,[device.id],target), /最新版本/);
  assert.throws(() => fromSelection(v2,[device.id]), /已关联/);
  assert.throws(() => removeHistoricSnapshot(v2,base), /引用/);
  assert.throws(() => removeHistoricSnapshot(v2,target), /历史版本/);
  assert.throws(() => deleteMaster(v2,base.master.id), /关联实例/);
  const detached = detachInstance(v2,device.groupId);
  assert.deepEqual(detached.elements.find(e => e.id === device.id), device);
  assert.deepEqual(removeHistoricSnapshot(detached,base).componentTemplates,[target]);
  assert.deepEqual(deleteMaster(detached,base.master.id).componentTemplates,[]);
});

test('revision from a live instance remaps anchors and keeps stable member IDs across additions', () => {
  const {v1, base, device, station} = fixture();
  const local = structuredClone(v1);
  const newMember = {...createElement('text',90,731),text:'标注',layer:19};
  local.elements.push(newMember);
  const author = fromSelection(local, [device.id,newMember.id],base);
  const source = saveSnapshot(local,author), [target] = masterHeads(source);
  assert.deepEqual(target.elements.slice(0,-1).map(e => e.id),base.elements.map(e => e.id));
  assert.equal(source.elements.at(-1).componentRef.templateId,target.id);
  const plan = reviewInstances(source,target,{scene:station('south')});
  assert.ok(plan.rows[0].changes.some(c => c.field === 'added'));
  const [saved] = applyUpgradePlan([plan],new Set([plan.rows[0].key]));
  assert.equal(saved.scene.elements.at(-1).text,'标注');
  assert.deepEqual(validateScene(saved.scene),[]);
});

test('copying a stock component creates a separate master and never edits the library', () => {
  const seed = {...builtInComponents[0], builtin:true};
  const saved = saveSnapshot(drawing('draft'),fromTemplate(seed));
  assert.ok(!('builtin' in masterHeads(saved)[0]));
  assert.notEqual(masterHeads(saved)[0].id,seed.id);
  assert.ok(!builtInComponents[0].master);
  const again = includeSnapshot(saved, structuredClone(masterHeads(saved)[0]));
  assert.equal(again,saved);
});

test('multi-drawing preview includes local bindings and protected instances, keeps unchecked groups on their old baseline', () => {
  const {v2,base,target,station} = fixture();
  const first = structuredClone(v2);
  const scene = instantiateComponent(station('other'),base,410,45);
  const second = scene.elements.at(-1).groupId;
  const remote = reviewInstances(v2,target,{scene,rowVersion:'14'},{editableIds:new Set(scene.elements.filter(e => e.groupId !== second).map(e => e.id))});
  const here = reviewInstances(v2,target,{scene:v2});
  assert.equal(here.rows[0].bindingCount,2);
  assert.ok(here.rows[0].changes.some(c => c.field === 'startAnchor' && c.kept));
  const keys = remote.rows.map(r => r.key);
  assert.match(remote.rows[1].error,/图层/);
  assert.throws(() => applyUpgradePlan([remote],new Set(keys)),/图层/);
  assert.throws(() => applyUpgradePlan([remote],new Set(['gone'])),/预览/);
  const [result] = applyUpgradePlan([remote],new Set([keys[0]]));
  assert.equal(result.rowVersion,'14');
  assert.equal(result.scene.elements.filter(e => e.componentRef.templateId === target.id).length,10);
  assert.ok(result.scene.elements.filter(e => e.groupId === second).every(e => e.componentRef.templateId === base.id));
  assert.equal(scene.componentTemplates.length,1);
  assert.deepEqual(first,v2);
});

test('divergent snapshots, missing baselines and downgrades block updates', () => {
  const {v2,base,target,station} = fixture();
  const local = structuredClone(station('remote'));
  local.componentTemplates[0].name = '同号异本';
  assert.throws(() => includeSnapshot(local,base),/不同内容/);
  assert.match(reviewInstances(v2,target,{scene:local}).rows[0].error,/不同快照/);
  assert.match(reviewInstances({...v2,componentTemplates:[target]},target,{scene:station('r')}).rows[0].error,/基准版本/);
  const later = includeSnapshot(station('r'),{...target,id:'third',master:{id:base.master.id,version:3}});
  assert.match(reviewInstances(v2,target,{scene:later}).rows[0].error,/禁止降级/);
});

test('preview checks the draft, project and each existing screen version before saving', async () => {
  const {station} = fixture();
  const page = {projectId:'p',revisionRowVersion:'13',screens:[{screenId:'a',rowVersion:'2'}]};
  const rec = {scene:station('a'),rowVersion:'2',revisionRowVersion:'13'};
  const read = (patch,ids=['a']) => readDraftRecords({get:async()=>({...rec,...patch})},page,ids);
  assert.deepEqual(await read({}),[rec]);
  for (const patch of [{rowVersion:'3'},{revisionRowVersion:'14'},{scene:station('b')}])
    await assert.rejects(read(patch),/版本已变化/);
  await assert.rejects(read({},['a','a']),/1～16/);
  await assert.rejects(read({},['x']),/目录/);
});

test('existing screen versions travel with the exact operation and timeout recovery never resubmits', async () => {
  const context = {projectId:'p',revisionId:'draft',actorUserId:'tester'};
  const store = new Map();
  const storage = {getItem:k=>store.get(k),setItem:(k,v)=>store.set(k,v), removeItem:k=>store.delete(k)};
  const scenes = ['one','two'].map(drawing);
  const expectedVersions = new Map([['two','8'],['one','5']]);
  let receipt, calls = 0;
  const client = {async saveBatch(operationId, entries, revision) {
    calls++;
    assert.equal(revision,'45');
    assert.deepEqual(entries.map(e => e.expectedScreenRowVersion), ['5','8']);
    receipt = {schemaVersion:1, ...context,operationId,revisionRowVersion:'47',
      screens:[{screenId:'one',rowVersion:'6'},{screenId:'two',rowVersion:'9'}]};
    throw Object.assign(new Error('timeout'),{status:0});
  },async batchOperation(id) {assert.equal(receipt.operationId,id);return receipt;}};
  await assert.rejects(saveScreenBatch(client,context,scenes,'45',{storage,expectedVersions:new Map()}),/画面版本/);
  await assert.rejects(saveScreenBatch(client,context,scenes,'45',{storage,expectedVersions}),/timeout/);
  const intent = readScreenBatch(context,storage);
  assert.deepEqual(intent.screens.map(s => s.expectedScreenRowVersion), ['5','8']);
  await assert.rejects(saveScreenBatch(client,context,scenes,'45',{storage,expectedVersions}),/待核验/);
  await reconcileScreenBatch(client,context,intent,{storage});
  assert.equal(calls,1);
  assert.equal(store.size,0);
});

test('preview flags a destination with no room for the target snapshot before selection', () => {
  const {v2,target,station} = fixture();
  const scene = station('full');
  for (let i = 0; i < 31; i++) scene.componentTemplates.push({...builtInComponents[0], id:'local-' + i});
  assert.deepEqual(validateScene(scene),[]);
  const plan = reviewInstances(v2,target,{scene});
  assert.match(plan.rows[0].error,/32/);
  assert.throws(() => applyUpgradePlan([plan],new Set([plan.rows[0].key])),/32/);
  assert.equal(scene.componentTemplates.length,32);
});
