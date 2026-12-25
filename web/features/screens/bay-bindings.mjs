import {collectBindings, validateScene} from './model.mjs';
import {editorLayers} from './drawing-layers.mjs';
import {elementBounds, selectedElementIds} from './geometry.mjs';
import {semanticEqual} from './common-selection-value.mjs';
import {ScreenEditError} from './editing.mjs';
import {directoryChoiceKey} from './binding-directory.mjs';
import {validId} from '../data/model.mjs';
import {twoTerminalSwitches} from './state-config.mjs';

const fail = message => {throw new ScreenEditError('BAY_BINDING_INVALID', message);};
const sourceLabel = binding => binding ? `${binding.nodeId},${binding.pointId}` : '未绑定';
const stateTypes = new Set(['single_point', 'double_point', 'enumeration']);
const measurementTypes = new Set(['analog', 'counter']);
export const bayPasteLimit = 300000;

// Rank groups by their actual bounds and slots by first appearance in the scene.
// Names and leading numbers are only for the operator's visual cross-check.
export function bayBindingSlots(scene, ids, editableIds) {
  if (scene.collector) fail('集电线路请在专用装置清单中关联采集点。');
  const available = new Set(scene.elements.map(e => e.id));
  if (!Array.isArray(ids) || ids.length > 2000 || ids.some(id => !available.has(id)))
    fail('选区已变化，请重新选择间隔。');
  const selected = new Set(selectedElementIds(scene, ids));
  const editable = new Set(editableIds), {protectedIds} = editorLayers(scene);
  const groups = new Map();
  for (const element of scene.elements) {
    if (!selected.has(element.id)) continue;
    if (!element.groupId) {
      if (element.bindingSlot) fail('选区含未分组的绑定槽，请先按间隔分组。');
      continue;
    }
    const id = element.groupId, box = elementBounds(element);
    if (!groups.has(id)) groups.set(id, {id, top:box.top, left:box.left, slots:new Map(), labels:[], locked:false});
    const group = groups.get(id);
    group.left = Math.min(group.left, box.left);
    group.top = Math.min(group.top, box.top);
    if (!editable.has(element.id) || protectedIds.has(element.id)) group.locked = true;
    if (element.kind === 'text' && !element.binding && !element.bindingSlot && element.text.trim())
      group.labels.push(element.text.trim());
    const slot = element.bindingSlot;
    if (!slot) continue;
    if (!group.slots.has(slot.key)) group.slots.set(slot.key, {slot, elements:[]});
    const row = group.slots.get(slot.key);
    if (!semanticEqual(row.slot, slot)) fail(`同一间隔的槽“${slot.key}”存在名称、类型、单位或精度冲突。`);
    row.elements.push(element);
  }
  const bays = [...groups.values()].filter(group => group.slots.size)
    .sort((a,b) => a.top - b.top || a.left - b.left);
  if (bays.length < 2) fail('请选择至少两个带绑定槽的间隔组。');
  if (bays.some(group => group.locked)) fail('选区含锁定、隐藏或不可编辑的间隔，请先调整图层或选区。');
  return bays.flatMap((group, index) => {
    const name = group.labels.find(label => /^\d{1,12}(?:$|\s|[·#号]|Q[FS])/.test(label))
      || group.labels[0] || group.id;
    return [...group.slots.values()].map(({slot, elements}) => ({
      bay:index + 1, name, groupId:group.id, slot, elements,
      before:[...new Set(elements.map(e => sourceLabel(e.binding)))],
    }));
  });
}

export function bayLines(source) {
  if (typeof source !== 'string' || source.length > bayPasteLimit) fail('粘贴内容过长，请按每个槽一行填写。');
  return source.replace(/^\uFEFF/, '').replace(/\r\n?/g, '\n').replace(/\n$/, '').split('\n');
}

function directory(choices) {
  if (!Array.isArray(choices) || choices.length > 1000) fail('授权点目录超出范围，请缩小搜索条件。');
  const lookup = new Map();
  for (const point of choices) {
    if (!validId(point?.pointId) || lookup.has(point.pointId) || !Array.isArray(point.nodes)
      || point.nodes.length > 16 || !point.nodes.every(validId) || new Set(point.nodes).size !== point.nodes.length)
      fail('授权点目录无效或含重复来源，请重新读取。');
    lookup.set(point.pointId, point);
  }
  return lookup;
}

function resolve(row, input, lookup) {
  if (!input) return {issue:'缺少映射'};
  const parts = input.split(/[,\t]/).map(s => s.trim());
  if (![2,4].includes(parts.length) || !parts.slice(0,2).every(validId))
    return {issue:'请填节点 ID 和点 ID，开关可另填分位值、合位值'};
  const [nodeId, pointId, open, closed] = parts;
  if (!lookup) return {issue:'待核对目录'};
  const point = lookup.get(pointId);
  if (!point || !point.nodes.includes(nodeId)) return {issue:'未在授权目录找到此来源'};
  const {property, unit, decimals} = row.slot;
  if (property === 'state' && !stateTypes.has(point.type)) return {issue:'需要单点、双点或枚举'};
  if (property === 'value' && !measurementTypes.has(point.type)) return {issue:'需要模拟量或累计量'};
  if (unit && unit !== point.unit) return {issue:`单位不符，点位为 ${point.unit || '未设置'}`};
  const target = {pointId, nodeId, property, unit, decimals};
  // A four-column spreadsheet leaves the final two cells blank on measurement rows.
  if (open || closed) {
    if (property !== 'state' || !row.elements.some(e => twoTerminalSwitches.includes(e.kind)))
      return {issue:'仅断路器、隔离开关等兼容开关状态槽可填分合值'};
    if (open === closed || [open,closed].some(v => !v || v.length > 128 || /[\u0000-\u001f\u007f-\u009f]/.test(v)))
      return {issue:'分合值须不同，分别为 1～128 个有效字符'};
    if (point.type === 'single_point' && !['0,1','1,0','true,false','false,true'].includes([open,closed].join(',')))
      return {issue:'单点请按分、合顺序填写 0 和 1，或 true 和 false'};
    if (point.type === 'double_point' && !['on,off','off,on'].includes([open,closed].join(',')))
      return {issue:'双点请按分、合顺序填写 off 和 on'};
    target.states = [{value:open, label:'分', color:'#16803c', meaning:'open'},
      {value:closed, label:'合', color:'#c62828', meaning:'closed'}];
  }
  return {point, target};
}

function mappedBinding(element, target) {
  const old = element.binding;
  const same = old && old.pointId === target.pointId && old.nodeId === target.nodeId && old.property === target.property;
  return {...target, states:structuredClone(target.states ?? (same ? old.states : []))};
}

function inconsistentContacts(links) {
  const values = new Map();
  for (const row of links) for (const element of row.elements) {
    const {states} = mappedBinding(element, row.target);
    for (const {value, meaning} of states) {
      if (meaning !== 'open' && meaning !== 'closed') continue;
      const code = row.point.type === 'single_point' && ['true','false'].includes(value) ? (value === 'true' ? '1' : '0') : value;
      if (values.has(code) && values.get(code) !== meaning) return true;
      values.set(code, meaning);
    }
  }
  return false;
}

/** A preview can report individual failures, but a candidate exists only for a complete, valid batch. */
export function previewBayBindings(scene, {ids, editableIds, source, choices, loaded, allowShared = false}) {
  const slots = bayBindingSlots(scene, ids, editableIds);
  const lines = bayLines(source), lookup = loaded ? directory(choices) : null;
  const owners = new Map();
  const rows = slots.map((row, index) => {
    const input = (lines[index] || '').replace(/^ +| +$/g, '');
    const result = {...row, index, input, ...resolve(row, input, lookup)};
    if (result.target) {
      const key = directoryChoiceKey(result.target.pointId, result.target.nodeId);
      if (!owners.has(key)) owners.set(key, []);
      owners.get(key).push(result);
    }
    return result;
  });
  let shared = 0;
  for (const links of owners.values()) if (links.length > 1) {
    shared += links.length;
    const conflicting = inconsistentContacts(links);
    for (const row of links) {
      row.shared = true;
      if (conflicting) row.issue = '共用来源的分合含义冲突';
      else if (!allowShared) row.issue = `与第 ${(links[0] === row ? links[1] : links[0]).index + 1} 行共用来源`;
    }
  }
  const changes = new Map();
  let changed = 0, clearedStates = 0;
  for (const row of rows) {
    if (row.issue) continue;
    for (const element of row.elements) {
      const binding = mappedBinding(element, row.target);
      if (semanticEqual(element.binding, binding)) continue;
      if (element.binding?.states.length && !binding.states.length) row.clearsStates = true;
      if (element.binding?.states.length && row.target.states && !semanticEqual(element.binding.states, binding.states))
        row.replacesStates = true;
      changes.set(element.id, binding);
      row.changed = true;
    }
    if (row.changed) changed++;
    if (row.clearsStates) clearedStates++;
  }
  const invalid = rows.filter(row => row.issue).length;
  const preview = {rows, shared, invalid, changed, clearedStates, bays:rows.at(-1).bay, error:'', candidate:null};
  if (lines.length > rows.length) preview.error = `多出 ${lines.length - rows.length} 行映射，请按预览行号核对。`;
  if (invalid || preview.error || !loaded || !changed) return preview;
  const next = {...scene, elements:scene.elements.map(e => changes.has(e.id) ? {...e, binding:changes.get(e.id)} : e)};
  preview.pointCount = collectBindings(next).length;
  preview.error = validateScene(next)[0] || '';
  if (!preview.error) preview.candidate = next;
  return preview;
}

export function applyBayBindings(scene, options) {
  const preview = previewBayBindings(scene, options);
  if (!preview.candidate) {
    const first = preview.rows.find(row => row.issue);
    fail(preview.error || (first ? `第 ${first.index + 1} 行：${first.issue}。` : '点位绑定没有变化。'));
  }
  return preview.candidate;
}
