import assert from 'node:assert/strict';
import test from 'node:test';
import {captureStyle, applyStyle, previewTextReplacements, applyTextReplacements} from '../features/screens/paint-tools.mjs';
import {createScene, createElement, createHistory, commit, undo, redo, validateScene} from '../features/screens/model.mjs';

const element = (id, kind, extra = {}) => ({...createElement(kind), id, ...extra});
const text = (id, value, extra) => element(id, 'text', {text:value, ...extra});
const sceneWith = (...elements) => ({...createScene('project', 'main', '文字与格式'), elements});
const binding = {nodeId:'n', pointId:'station', property:'state', unit:'', decimals:0,
  states:[{value:'0', label:'主站', meaning:'open', color:'#143c55'}]};
const gradient = {direction:'diagonal', from:'#101010', to:'#ececec'};
const blue = {stroke:'#113366', fill:'#5588ff', strokeWidth:3};

test('format painter transfers only paint fields and preserves target identity, bindings and wire endpoints', () => {
  const source = element('source', 'breaker', {...blue, text:'主站', binding, rotation:90, layer:45,
    groupId:'group-a', equipmentId:'pump'});
  const style = captureStyle(source);
  assert.deepEqual(style, blue);
  const wire = element('line', 'wire', {x:122, y:100, startAnchor:{elementId:'load', terminal:1}});
  const target = element('load', 'breaker', {equipmentId:'load-1', binding, statusBindings:{alarm:binding}, layer:52});
  const original = sceneWith(source, wire, target);
  const snapshot = structuredClone(original);
  const result = applyStyle(original, ['load','line'], style);
  assert.deepEqual(result.elements[1], {...wire, ...blue});
  assert.deepEqual(result.elements[2], {...target, ...blue});
  assert.equal(result.elements[0], source);
  assert.deepEqual(original, snapshot);
});

test('gradient styles are independent per surface and solid or transparent paint removes an old gradient', () => {
  const source = element('source', 'rectangle', {...blue, fillGradient:{...gradient}});
  const style = captureStyle(source);
  source.fillGradient.from = '#010101';
  assert.deepEqual(style.fillGradient, gradient);
  const original = sceneWith(element('a','roundRectangle'), element('b','ellipse'));
  const painted = applyStyle(original, ['a','b'], style);
  assert.deepEqual(painted.elements[0].fillGradient, gradient);
  assert.notEqual(painted.elements[0].fillGradient, style.fillGradient);
  assert.notEqual(painted.elements[0].fillGradient, painted.elements[1].fillGradient);
  const solid = applyStyle(painted, ['a'], blue);
  assert.equal(Object.hasOwn(solid.elements[0], 'fillGradient'), false);
  const cleared = applyStyle(painted, ['b'], {...blue, fill:'none'});
  assert.equal(Object.hasOwn(cleared.elements[1], 'fillGradient'), false);
  assert.deepEqual(validateScene(cleared), []);
});

test('format painter rejects fixed illustrations, incompatible gradients, stale IDs and invalid scenes atomically', () => {
  for (const kind of ['isoCircuitBreaker', 'scSmokeDetector', 'image'])
    assert.throws(() => captureStyle(element('fixed', kind)), /固定外观/);
  const original = sceneWith(element('a','rectangle'), element('b','isoCircuitBreaker'),
    element('c','rectangle',{binding}), element('d','wire'));
  const snapshot = structuredClone(original);
  assert.throws(() => applyStyle(original, ['a','b'], blue), /固定外观/);
  for (const id of ['c','d'])
    assert.throws(() => applyStyle(original, ['a',id], {...blue, fillGradient:gradient}), /渐变/);
  assert.throws(() => applyStyle(original, ['a','missing'], blue), /不存在/);
  assert.throws(() => applyStyle(original, ['a'], {...blue, binding}), /格式刷/);
  assert.throws(() => applyStyle(original, ['a'], {...blue, strokeWidth:21}), /线宽/);
  assert.throws(() => applyStyle({...original, width:0}, ['a'], blue), /未应用/);
  assert.deepEqual(original, snapshot);
});

test('literal replacements honor editable and selected IDs without changing data, navigation or equipment references', () => {
  const original = sceneWith(text('top','主站.*主站.*'), text('bottom','主站.*'), text('locked','主站.*'),
    text('dynamic','主站.*',{binding}), text('nav','主站.*',{linkScreenId:'second'}),
    text('device','主站.*',{equipmentId:'station'}), text('status','主站.*',{statusBindings:{alarm:binding}}),
    text('slot','主站.*',{bindingSlot:{key:'station', label:'主站.*', property:'state', unit:'', decimals:0}}),
    element('measure','value',{text:'主站.*'}));
  const snapshot = structuredClone(original);
  const options = {find:'主站.*', replace:'$&$1', editableIds:original.elements.map(e=>e.id).filter(id=>id!=='locked')};
  const preview = previewTextReplacements(original, options);
  assert.deepEqual(preview.rows.map(r=>r.after), ['$&$1$&$1', '$&$1']);
  assert.equal(preview.occurrences, 3);
  assert.equal(preview.skipped, 6);
  const selected = {...options, ids:['bottom','locked']};
  assert.deepEqual(previewTextReplacements(original, selected).rows.map(r=>r.id), ['bottom']);
  assert.throws(() => applyTextReplacements(original, selected, ['top','bottom']), /不可编辑/);
  assert.throws(() => applyTextReplacements(original, options, ['bottom','locked']), /不可编辑/);
  assert.equal(previewTextReplacements(original, {...options, ids:[]}).rows.length, 0);
  assert.equal(previewTextReplacements(original, {...options, editableIds:[]}).rows.length, 0);
  const {scene,ids} = applyTextReplacements(original, options, ['top']);
  assert.deepEqual(ids, ['top']);
  assert.equal(scene.elements[0].text, '$&$1$&$1');
  assert.deepEqual(scene.elements.slice(1), original.elements.slice(1));
  assert.deepEqual(original, snapshot);
});

test('an oversized replacement prevents the whole selected batch, with no truncation or partial writes', () => {
  const original = sceneWith(text('a','a'.repeat(256)), text('b','a'.repeat(257)));
  const options = {find:'a', replace:'甲乙', editableIds:['a','b']};
  const [good, bad] = previewTextReplacements(original, options).rows;
  assert.equal(good.after.length, 512);
  assert.equal(bad.after, null);
  assert.throws(() => applyTextReplacements(original, options, ['a','b']), /512/);
  assert.throws(() => previewTextReplacements(original, {...options,replace:'甲'.repeat(513)}), /512/);
  assert.equal(original.elements[0].text, 'a'.repeat(256));
  assert.equal(applyTextReplacements(original, options, ['a']).scene.elements[0].text.length, 512);
  assert.throws(() => applyTextReplacements({...original, width:0}, options, ['a']), /未应用/);
});

test('locked and hidden layers and their mixed groups stay protected with a stale edit allowlist', () => {
  const scene = sceneWith(text('a','T1'), text('b','T1',{drawingLayerId:'off'}),
    text('c','T1',{drawingLayerId:'locked', groupId:'g'}), text('d','T1',{groupId:'g'}));
  scene.drawingLayers = [
    {id:'base',name:'默认层',locked:false,hidden:false},
    {id:'off',name:'隐藏',locked:false,hidden:true},
    {id:'locked',name:'锁定',locked:true,hidden:false},
  ];
  const options = {find:'T1', replace:'T2', editableIds:['a','b','c','d']};
  assert.deepEqual(previewTextReplacements(scene, options).rows.map(r=>r.id), ['a']);
  for (const id of ['b','c','d']) {
    assert.throws(() => applyTextReplacements(scene, options, ['a',id]), /不可编辑/);
    assert.throws(() => applyStyle(scene, ['a',id], blue), /锁定或隐藏/);
  }
});

test('an empty replacement removes exact matches in one undoable batch, while an empty search or no-op is rejected', () => {
  const original = sceneWith(text('a','T1 进线'), text('b','T1 '), text('c','t1 进线'));
  const options = {find:'T1 ', replace:'', editableIds:['a','b','c']};
  assert.throws(() => applyTextReplacements(original, {...options, find:''}, ['a']), /查找/);
  assert.throws(() => applyTextReplacements(original, {...options, replace:options.find}, ['a']), /查找/);
  const {scene,ids} = applyTextReplacements(original, options, ['a','b']);
  assert.deepEqual(ids, ['a','b']);
  assert.deepEqual(scene.elements.map(e=>e.text), ['进线', '', 't1 进线']);
  const history = commit(createHistory(original), scene, '查找替换');
  assert.deepEqual(undo(history).present, original);
  assert.deepEqual(redo(undo(history)).present, scene);
});
