import test from 'node:test';
import assert from 'node:assert/strict';
import {createScene, createElement, createHistory, commit, undo, redo, validateScene} from '../features/screens/model.mjs';
import {bayBindingSlots, previewBayBindings, applyBayBindings, bayPasteLimit} from '../features/screens/bay-bindings.mjs';

const element = (kind, id, extra) => ({...createElement(kind), id, ...extra});
const point = (pointId, type = 'single_point', unit = '') => ({pointId, name:'同名点', nodes:['node'], type, unit});
const slot = (key, label, property = 'state', unit = '') => ({key, label, property, unit, decimals:property === 'state' ? 0 : 1});
const state = slot('position', '开关状态'), amps = slot('amps', '电流', 'value', 'A'), watts = slot('watts', '功率', 'value', 'kW');
const originalBinding = (pointId, nodeId = 'node') => ({pointId, nodeId, property:'state', unit:'', decimals:0,
  states:[{value:'1', label:'合位', meaning:'closed', color:'#bb1122'}]});

function fixture(count = 2) {
  const scene = {...createScene('project','screen','跨间隔'), width:4000};
  const choices = [], lines = [];
  for (let i = 1; i <= count; ++i) {
    const id = `bay-${i}`, base = {x:200*(i-1), y:50, groupId:id};
    // Deliberately reverse storage order. One switch slot drives both a glyph and a caption.
    scene.elements.unshift(
      element('text', `${id}-name`, {...base, text:String(i).padStart(3,'0') + ' 线路'}),
      element('breaker', `${id}-switch`, {...base, bindingSlot:{...state}, equipmentId:`device-${i}`}),
      element('text', `${id}-status`, {...base, bindingSlot:{...state}, text:'待绑定'}),
      element('value', `${id}-amps`, {...base, bindingSlot:{...amps}}),
      element('value', `${id}-watts`, {...base, bindingSlot:{...watts}}));
    choices.push(point(`s-${i}`), point(`a-${i}`, 'analog', 'A'), point(`w-${i}`, 'counter', 'kW'));
    lines.push(`node,s-${i}`, `node\ta-${i}`, `node,w-${i}`);
  }
  const ids = scene.elements.map(e => e.id);
  return {scene, options:{ids, editableIds:ids, choices, loaded:true, source:lines.join('\r\n')+'\r\n'}};
}

test('twelve bays and three slots per bay produce 36 independent references in a single history step', () => {
  const {scene, options} = fixture(12);
  const original = structuredClone(scene);
  const preview = previewBayBindings(scene, options);
  assert.equal(preview.bays, 12);
  assert.equal(preview.rows.length, 36);
  assert.equal(preview.changed, 36);
  assert.equal(preview.pointCount, 36);
  assert.equal(preview.rows[0].name, '001 线路');
  assert.equal(preview.rows[35].name, '012 线路');
  assert.deepEqual(preview.rows.slice(0,3).map(row => row.slot.key), ['position','amps','watts']);
  const next = applyBayBindings(scene, options);
  assert.deepEqual(validateScene(next), []);
  assert.deepEqual(scene, original);
  const byId = new Map(next.elements.map(e => [e.id,e]));
  for (let i = 1; i <= 12; ++i) {
    const glyph = byId.get(`bay-${i}-switch`), caption = byId.get(`bay-${i}-status`);
    assert.equal(glyph.binding.pointId, `s-${i}`);
    assert.equal(glyph.equipmentId, `device-${i}`);
    assert.deepEqual(glyph.binding, caption.binding);
    assert.notEqual(glyph.binding, caption.binding);
    assert.equal(byId.get(`bay-${i}-amps`).binding.pointId, `a-${i}`);
    assert.equal(byId.get(`bay-${i}-watts`).binding.pointId, `w-${i}`);
  }
  const history = commit(createHistory(scene), next, '跨间隔批量改绑');
  assert.deepEqual(undo(history).present, original);
  assert.deepEqual(redo(undo(history)).present, next);
  assert.throws(() => applyBayBindings(next, options), /没有变化/);
});

test('numbered labels are display-only and rows stay aligned across blank, malformed and extra lines', () => {
  const {scene, options} = fixture();
  const lines = options.source.trim().split('\r\n');
  const missing = {...options, source:lines.map((s,i) => i === 1 ? '' : s).join('\n')};
  const preview = previewBayBindings(scene, missing);
  assert.equal(preview.invalid, 1);
  assert.equal(preview.rows[2].target.pointId, 'w-1');
  assert.equal(preview.candidate, null);
  assert.throws(() => applyBayBindings(scene, missing), /第 2 行.*缺少/);
  for (const bad of ['node,s-1,extra','node,同名点','node,=1','s-1','node,']) {
    assert.throws(() => applyBayBindings(scene, {...options, source: [bad, ...lines.slice(1)].join('\n')}), /第 1 行/);
  }
  assert.throws(() => applyBayBindings(scene, {...options, source:options.source+'node,s-3'}), /多出 1 行/);
  assert.throws(() => applyBayBindings(scene, {...options, source:'x'.repeat(bayPasteLimit+1)}), /过长/);
  assert.deepEqual(scene.elements.filter(e => e.binding), []);
});

test('each source and type is rechecked against the current authorized directory, without name fallback', () => {
  const {scene, options} = fixture();
  assert.throws(() => applyBayBindings(scene, {...options, loaded:false}), /待核对目录/);
  assert.throws(() => applyBayBindings(scene, {...options, choices:options.choices.slice(1)}), /授权目录/);
  assert.throws(() => applyBayBindings(scene, {...options, choices:[...options.choices,options.choices[0]]}), /重复来源/);
  const change = (i, fields) => ({...options, choices:options.choices.map((p,index) => index === i ? {...p,...fields} : p)});
  assert.throws(() => applyBayBindings(scene, change(0,{nodes:['other']})), /授权目录/);
  assert.throws(() => applyBayBindings(scene, change(0,{type:'analog'})), /单点/);
  assert.throws(() => applyBayBindings(scene, change(1,{type:'enumeration'})), /模拟量/);
  assert.throws(() => applyBayBindings(scene, change(1,{unit:'kA'})), /单位/);
  for (const type of ['double_point','enumeration']) assert.ok(applyBayBindings(scene, change(0,{type})));
});

test('cross-slot reuse requires confirmation, while duplicate visuals of one slot share by design', () => {
  const {scene, options} = fixture();
  const overlap = {...options, source:options.source.replace('node,s-2', 'node,s-1')};
  const preview = previewBayBindings(scene, overlap);
  assert.equal(preview.shared, 2);
  assert.equal(preview.invalid, 2);
  assert.throws(() => applyBayBindings(scene, overlap), /共用来源/);
  assert.equal(previewBayBindings(scene, {...overlap, allowShared:true}).pointCount, 5);
});

test('existing state mappings remain only on the exact same source and never migrate between points or nodes', () => {
  const {scene, options} = fixture();
  const first = scene.elements.find(e => e.id === 'bay-1-switch');
  first.binding = originalBinding('s-1');
  first.statusBindings = {alarm:originalBinding('aux')};
  scene.elements.find(e => e.id === 'bay-1-status').binding = originalBinding('s-1','other');
  scene.elements.find(e => e.id === 'bay-2-switch').binding = originalBinding('old');
  const preview = previewBayBindings(scene, options);
  assert.equal(preview.clearedStates, 2);
  assert.equal(preview.pointCount, 7);
  const next = applyBayBindings(scene, options);
  const read = id => next.elements.find(e => e.id === id);
  assert.deepEqual(read(first.id), first);
  assert.deepEqual(read('bay-1-status').binding.states, []);
  assert.deepEqual(read('bay-2-switch').binding.states, []);
});

test('invalid groups, protected members and metadata conflicts stop the batch', () => {
  const {scene, options} = fixture();
  const {ids, editableIds} = options;
  assert.throws(() => bayBindingSlots(scene, ids.slice(0,5), editableIds), /至少两个/);
  assert.throws(() => bayBindingSlots(scene, ids, editableIds.slice(1)), /锁定/);
  assert.throws(() => bayBindingSlots({...scene, collector:{}}, ids, editableIds), /集电线路/);
  scene.elements[2].bindingSlot.label = '冲突';
  assert.throws(() => applyBayBindings(scene, options), /冲突/);
  scene.elements[2].bindingSlot.label = state.label;
  scene.drawingLayers = [{id:'base',name:'默认层',locked:true,hidden:false}];
  assert.throws(() => applyBayBindings(scene, options), /锁定/);
});

test('the final scene cap includes unselected references, and a failed batch leaves them intact', () => {
  const {scene, options} = fixture();
  for (let i=0; i<251; ++i) scene.elements.push(element('text', `extra-${i}`, {binding:originalBinding(`extra-${i}`)}));
  const snapshot = structuredClone(scene);
  assert.throws(() => applyBayBindings(scene, options), /256/);
  assert.deepEqual(scene, snapshot);
  scene.elements.pop();
  assert.equal(previewBayBindings(scene, options).pointCount, 256);
});

test('optional open and closed columns preserve explicit polarity and leave blanks unassigned', () => {
  const {scene, options} = fixture();
  const source = options.source.replace('node,s-1','node\ts-1\t1\t0').replace('node\ta-1','node\ta-1\t\t');
  const next = applyBayBindings(scene, {...options, source});
  const binding = id => next.elements.find(e => e.id === id).binding;
  assert.deepEqual(binding('bay-1-switch').states.map(s => [s.value,s.meaning]), [['1','open'],['0','closed']]);
  assert.deepEqual(binding('bay-1-switch'), binding('bay-1-status'));
  assert.deepEqual(binding('bay-1-amps').states, []);
  assert.deepEqual(binding('bay-2-switch').states, []);
  const updated = previewBayBindings(next, {...options, source:source.replace('\t1\t0','\t0\t1')});
  assert.equal(updated.rows[0].replacesStates, true);
  assert.equal(updated.changed, 1);
  for (const bad of ['1,1','0,','on,off','1,true','2,1']) {
    assert.throws(() => applyBayBindings(scene, {...options, source:source.replace('\t1\t0',',' + bad)}), /第 1 行/);
  }
  assert.throws(() => applyBayBindings(scene, {...options, source:source.replace('a-1\t\t','a-1\t1\t0')}), /仅断路器/);
});

test('native double-point contradictions cannot become normal switch positions and enum codes stay literal', () => {
  const {scene, options} = fixture();
  const choices = options.choices.map(p => p.pointId === 's-1' ? {...p, type:'double_point'}
    : p.pointId === 's-2' ? {...p, type:'enumeration'} : p);
  const source = options.source.replace('node,s-1','node,s-1,on,off').replace('node,s-2','node,s-2,OUT,IN');
  const rows = previewBayBindings(scene, {...options, choices, source}).rows;
  assert.equal(rows[0].target.states[0].value, 'on');
  assert.equal(rows[3].target.states[1].value, 'IN');
  for (const bad of ['intermediate','indeterminate','1']) {
    assert.throws(() => applyBayBindings(scene, {...options, choices, source:source.replace(',on,',','+bad+',')}), /双点/);
  }
});

test('opposite polarities on the same source are rejected even when sharing is confirmed', () => {
  const {scene, options} = fixture();
  const source = options.source.replace('node,s-1','node,s-1,1,0').replace('node,s-2','node,s-1,false,true');
  assert.throws(() => applyBayBindings(scene, {...options, source, allowShared:true}), /分合含义冲突/);
  assert.ok(applyBayBindings(scene, {...options, source:source.replace('false,true','true,false'), allowShared:true}));
});
