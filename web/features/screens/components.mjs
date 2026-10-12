import {collectBindings, kinds, validateScene} from './model.mjs';
import {selectedElementIds, selectionBounds} from './geometry.mjs';
import {normalizeSelectionSnippet, pasteSelection, ScreenEditError, serializeSelection} from './editing.mjs';

const clone = value => structuredClone(value);
const own = (object, key) => Object.hasOwn(object, key);
const finite = value => typeof value === 'number' && Number.isFinite(value);
const plain = value => value !== null && typeof value === 'object' && !Array.isArray(value)
  && [Object.prototype, null].includes(Object.getPrototypeOf(value));
const validId = value => typeof value === 'string' && /^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$/.test(value);
const labels = new Map(kinds.map(({kind, label}) => [kind, label]));
let idCounter = 0;
const freshId = prefix => `${prefix}-${globalThis.crypto?.randomUUID?.() ?? Date.now().toString(36)}-${(++idCounter).toString(36)}`;
const previewShell = () => ({schemaVersion: 1, projectId: 'component-preview', screenId: 'component-preview',
  name: '组件预览', width: 100, height: 100, background: '#ffffff', gridSize: 20, elements: [], resources: []});

function assertScene(scene) {
  const errors = validateScene(scene);
  if (errors.length) throw new ScreenEditError('SCENE_INVALID', '场景未通过校验，本次组件操作未应用。', errors);
}

function bounded(value) {
  try {
    if (new TextEncoder().encode(JSON.stringify(value)).length > 2097152)
      throw new ScreenEditError('COMPONENT_TOO_LARGE', '组件内容超过 2 MiB。');
  } catch (error) {
    if (error instanceof ScreenEditError) throw error;
    throw new ScreenEditError('COMPONENT_INVALID', '组件必须是可序列化的数据。');
  }
}

/** Uses the formal scene validator, including local resource closure and slot consistency. */
export function validateComponentTemplates(templates) {
  try {
    bounded(templates);
    return validateScene({...previewShell(), componentTemplates: templates});
  } catch (error) {
    return [error.message || '组件模板无法校验。'];
  }
}

export function validateComponent(template) {
  return validateComponentTemplates([template]);
}

function assertComponent(template) {
  const errors = validateComponent(template);
  if (errors.length) throw new ScreenEditError('COMPONENT_INVALID', '组件模板未通过校验，本次操作未应用。', errors);
}

function selection(scene, ids) {
  if (!Array.isArray(ids) || ids.length > 2000 || ids.some(id => !validId(id)))
    throw new ScreenEditError('COMPONENT_SELECTION_INVALID', '组件选择需要有界的图元 ID 列表。');
  const existing = new Set(scene.elements.map(element => element.id));
  if (ids.some(id => !existing.has(id)))
    throw new ScreenEditError('COMPONENT_SELECTION_INVALID', '选中图元已不存在，请重新选择。');
  const chosen = new Set(selectedElementIds(scene, ids));
  return scene.elements.filter(element => chosen.has(element.id));
}

function slotValid(slot) {
  return plain(slot) && Object.keys(slot).length === 5
    && ['key', 'label', 'property', 'unit', 'decimals'].every(key => own(slot, key))
    && validId(slot.key) && typeof slot.label === 'string' && slot.label.trim().length > 0 && slot.label.length <= 128
    && ['state', 'value'].includes(slot.property) && typeof slot.unit === 'string' && slot.unit.length <= 32
    && Number.isInteger(slot.decimals) && slot.decimals >= 0 && slot.decimals <= 6;
}

/** One slot can drive several visuals, but its complete metadata must agree. */
export function componentBindingSlots(scene, ids) {
  const slots = new Map();
  for (const element of selection(scene, ids)) if (element.bindingSlot) {
    const slot = element.bindingSlot;
    if (!slotValid(slot)) throw new ScreenEditError('COMPONENT_SLOT_INVALID', '选区含无效的绑定槽。');
    const signature = JSON.stringify([slot.label, slot.property, slot.unit, slot.decimals]);
    if (slots.has(slot.key) && slots.get(slot.key).signature !== signature)
      throw new ScreenEditError('COMPONENT_SLOT_CONFLICT', '同名绑定槽的名称、类型、单位和精度必须一致。');
    if (!slots.has(slot.key)) slots.set(slot.key, {signature, slot: clone(slot)});
  }
  return [...slots.values()].map(({slot}) => slot);
}

/** Capture an entire selected group; actual point and navigation references never enter a template. */
export function captureComponent(scene, ids, name) {
  assertScene(scene);
  if (typeof name !== 'string' || !name.trim() || name.length > 128)
    throw new ScreenEditError('COMPONENT_NAME_INVALID', '组件名称需要 1～128 个字符。');
  const chosen = selection(scene, ids);
  if (!chosen.length || chosen.length > 200)
    throw new ScreenEditError('COMPONENT_ELEMENT_LIMIT', '组件需要 1～200 个图元，选中组也计入。');
  const chosenIds = new Set(chosen.map(element => element.id));
  const usedKeys = new Set(chosen.filter(element => element.bindingSlot).map(element => element.bindingSlot.key));
  const automatic = new Map();
  let slotNumber = 0;
  const transformed = {...scene, elements: scene.elements.map(element => {
    if (!chosenIds.has(element.id)) return element;
    const result = clone(element);
    if (result.binding && !result.bindingSlot) {
      const binding = result.binding;
      const signature = JSON.stringify([binding.nodeId, binding.pointId, binding.property, binding.unit, binding.decimals]);
      if (!automatic.has(signature)) {
        let key;
        do { key = `slot-${++slotNumber}`; } while (usedKeys.has(key));
        usedKeys.add(key);
        automatic.set(signature, {key, label: `${labels.get(result.kind) || '量测'} ${slotNumber}`,
          property: binding.property, unit: binding.unit, decimals: binding.decimals});
      }
      result.bindingSlot = clone(automatic.get(signature));
    }
    return result;
  })};
  const snippet = serializeSelection(transformed, ids);
  const box = selectionBounds({...previewShell(), elements: snippet.elements}, snippet.elements.map(element => element.id));
  const template = {schemaVersion: 1, id: freshId('component'), name: name.trim(),
    width: Math.max(1, box.width), height: Math.max(1, box.height),
    elements: snippet.elements.map(element => ({...element, x: element.x - box.left, y: element.y - box.top})),
    resources: snippet.resources};
  assertComponent(template);
  return template;
}

/** A safe local SceneSvg input; it contains no runtime point binding or nested library. */
export function templateToScene(template) {
  assertComponent(template);
  return {...previewShell(), screenId: template.id, name: template.name,
    width: Math.max(100, template.width), height: Math.max(100, template.height),
    elements: clone(template.elements), resources: clone(template.resources)};
}

/** Every placement has independent element/resource IDs and one fresh, flat component group. */
export function instantiateComponent(scene, template, x, y, options = {}) {
  assertScene(scene);
  assertComponent(template);
  if (!plain(options) || Object.keys(options).some(key => key !== 'name')
    || (own(options, 'name') && (typeof options.name !== 'string' || !options.name.trim() || options.name.length > 128)))
    throw new ScreenEditError('COMPONENT_NAME_INVALID', '组件实例名称需要 1～128 个字符。');
  if (!finite(x) || !finite(y)) throw new ScreenEditError('COMPONENT_POSITION_INVALID', '组件插入位置需要有限坐标。');
  const referenced = new Set(template.elements.filter(element => element.kind === 'image').map(element => element.resourceId));
  const snippet = normalizeSelectionSnippet({schemaVersion: 1, type: 'powercomm-screen-selection',
    elements: template.elements, resources: template.resources.filter(resource => referenced.has(resource.id))});
  if (options.name) for (const element of snippet.elements) {
    if (element.kind === 'text' && !element.bindingSlot && element.text === template.name) element.text = options.name.trim();
  }
  const pasted = pasteSelection(scene, snippet, x, y);
  const inserted = new Set(pasted.ids);
  const existingGroups = new Set(pasted.scene.elements.map(element => element.groupId).filter(Boolean));
  let groupId;
  do { groupId = freshId('component-group'); } while (existingGroups.has(groupId));
  const result = {...pasted.scene, elements: pasted.scene.elements.map(element => inserted.has(element.id) ? {...element, groupId} : element)};
  assertScene(result);
  return result;
}

/** Apply all slots atomically. A null assignment explicitly clears that slot. */
export function applyComponentBindings(scene, ids, assignments, visiblePointChoices) {
  assertScene(scene);
  const chosen = selection(scene, ids);
  const slotted = chosen.filter(element => element.bindingSlot);
  const groups = new Set(slotted.map(element => element.groupId || `ungrouped:${element.id}`));
  if (groups.size > 1)
    throw new ScreenEditError('COMPONENT_GROUP_AMBIGUOUS', '批量绑定一次只处理一个组件组，请分别选择各实例。');
  const slots = componentBindingSlots(scene, ids);
  if (!slots.length) throw new ScreenEditError('COMPONENT_SLOT_EMPTY', '选中组件没有绑定槽。');
  if (!plain(assignments) || Object.keys(assignments).length !== slots.length
    || slots.some(slot => !own(assignments, slot.key)))
    throw new ScreenEditError('COMPONENT_ASSIGNMENTS_INCOMPLETE', '每个绑定槽都必须明确选择点位或清空，不能只应用部分映射。');
  const resolved = new Map();
  for (const slot of slots) {
    const assignment = assignments[slot.key];
    if (assignment === null) { resolved.set(slot.key, null); continue; }
    if (!plain(assignment) || Object.keys(assignment).some(key => !['pointId', 'nodeId', 'states'].includes(key))
      || !validId(assignment.pointId) || !validId(assignment.nodeId))
      throw new ScreenEditError('COMPONENT_ASSIGNMENT_INVALID', '槽映射只接受逻辑点、来源节点和可选的声明式状态映射。');
    if (!Array.isArray(visiblePointChoices) || visiblePointChoices.length > 1000
      || !visiblePointChoices.some(point => point?.pointId === assignment.pointId
        && Array.isArray(point.nodes) && point.nodes.includes(assignment.nodeId)))
      throw new ScreenEditError('COMPONENT_POINT_NOT_VISIBLE', '绑定点与来源必须来自当前已授权的点目录，请重新读取目录。');
    resolved.set(slot.key, {pointId: assignment.pointId, nodeId: assignment.nodeId,
      property: slot.property, unit: slot.unit, decimals: slot.decimals,
      states: own(assignment, 'states') ? clone(assignment.states) : []});
  }
  const chosenIds = new Set(slotted.map(element => element.id));
  const result = {...scene, elements: scene.elements.map(element => {
    if (!chosenIds.has(element.id)) return element;
    const copied = {...element};
    const binding = resolved.get(element.bindingSlot.key);
    if (binding === null) delete copied.binding;
    else copied.binding = clone(binding);
    return copied;
  })};
  if (collectBindings(result).length > 32)
    throw new ScreenEditError('COMPONENT_BINDING_CAPACITY', '整幅画面最多绑定 32 个不同来源点，本次映射未应用。');
  assertScene(result);
  return result;
}

function stockComponent(id, name, width, height, draw) {
  const elements = [];
  const add = (kind, x, y, w, h, extra = {}) => {
    const item = {id: `${id}-${elements.length + 1}`, kind, x, y, width: w, height: h,
      rotation: 0, layer: elements.length, templateVersion: 1, stroke: '#475569', fill: 'none', strokeWidth: 2, text: '', ...extra};
    elements.push(item);
    return item;
  };
  add('rectangle', 0, 0, width, height, {fill: '#ffffff', stroke: '#e2e8f0', strokeWidth: 1});
  add('text', 18, 14, width - 36, 28, {text: name, stroke: '#0f172a'});
  draw(add);
  return {schemaVersion: 1, id, name, width, height, elements, resources: []};
}
const slot = (key, label, property = 'value', unit = '', decimals = 1) => ({key, label, property, unit, decimals});
const wire = (add, x, y, dx, dy) => add('wire', x, y, Math.max(1, Math.abs(dx)), Math.max(1, Math.abs(dy)),
  {points: [{x: 0, y: 0}, {x: dx, y: dy}]});
const freeze = value => { if (value && typeof value === 'object') { Object.values(value).forEach(freeze); Object.freeze(value); } return value; };

/** Stable static definitions only: readings and real point identities are supplied per instance. */
export const builtInComponents = freeze([
  stockComponent('component-feeder', '馈线设备单元', 380, 330, add => {
    add('busbar', 30, 63, 202, 6, {strokeWidth: 4});
    wire(add, 128, 66, 0, 19);
    add('drawiconDisconnector', 108, 85, 40, 52);
    wire(add, 128, 137, 0, 16);
    add('drawiconSwitch', 108, 153, 40, 52, {bindingSlot: slot('breaker', '开关状态', 'state', '', 0)});
    wire(add, 128, 205, 0, 15);
    add('drawiconLoad', 108, 220, 40, 58);
    add('text', 251, 78, 110, 24, {text: '线路电流'});
    add('value', 251, 109, 110, 34, {text: '— A', bindingSlot: slot('current', '线路电流', 'value', 'A', 1)});
    add('text', 251, 164, 110, 24, {text: '开关状态'});
    add('text', 251, 195, 110, 30, {text: '待绑定', bindingSlot: slot('breaker', '开关状态', 'state', '', 0)});
    add('text', 18, 291, 344, 23, {text: '状态与量测 · 以绑定点为准', stroke: '#64748b'});
  }),
  stockComponent('component-fan', '风机运行单元', 330, 230, add => {
    add('motor', 26, 62, 74, 74);
    add('indicator', 138, 64, 18, 18, {fill: '#e2e8f0', bindingSlot: slot('running', '运行状态', 'state', '', 0)});
    add('text', 168, 59, 142, 28, {text: '待绑定', bindingSlot: slot('running', '运行状态', 'state', '', 0)});
    add('text', 137, 99, 170, 23, {text: '转速', stroke: '#64748b'});
    add('value', 137, 126, 170, 37, {text: '— r/min', bindingSlot: slot('speed', '转速', 'value', 'r/min', 0)});
    add('bar', 24, 181, 282, 24, {range: {minimum: 0, maximum: 100},
      bindingSlot: slot('load', '负载率', 'value', '%', 1)});
  }),
  stockComponent('component-climate', '温湿度监控卡', 380, 225, add => {
    for (const [index, label, unit, key, minimum, maximum] of [
      [0, '温度', '°C', 'temperature', -20, 80], [1, '相对湿度', '%', 'humidity', 0, 100]]) {
      const x = 20 + index * 184;
      add('text', x, 60, 148, 26, {text: label, stroke: '#64748b'});
      add('value', x, 96, 148, 46, {text: `— ${unit}`, bindingSlot: slot(key, label, 'value', unit, 1)});
      add('bar', x, 159, 148, 25, {range: {minimum, maximum}, bindingSlot: slot(key, label, 'value', unit, 1)});
    }
    add('text', 20, 194, 340, 20, {text: '数值与质量 · 以绑定点为准', stroke: '#64748b'});
  }),
  stockComponent('component-state-table', '设备状态表', 340, 226, add => {
    for (const [index, key, label] of [[0, 'running', '运行状态'], [1, 'fault', '故障状态'], [2, 'remote', '远方状态']]) {
      const y = 65 + index * 47;
      add('text', 20, y, 122, 29, {text: label});
      add('indicator', 167, y + 5, 18, 18, {fill: '#e2e8f0', bindingSlot: slot(key, label, 'state', '', 0)});
      add('text', 201, y, 118, 29, {text: '待绑定', bindingSlot: slot(key, label, 'state', '', 0)});
    }
  }),
  stockComponent('component-live-meter', '量测与实时趋势', 380, 244, add => {
    add('gauge', 22, 59, 144, 133, {range: {minimum: 0, maximum: 100},
      bindingSlot: slot('load', '负载率', 'value', '%', 1)});
    add('trend', 196, 69, 163, 112, {bindingSlot: slot('load', '负载率', 'value', '%', 1)});
    add('text', 195, 190, 166, 24, {text: '本次连接趋势', stroke: '#64748b'});
    add('text', 20, 216, 340, 20, {text: '本次连接 · 最近 64 次有效更新', stroke: '#64748b'});
  }),
  stockComponent('component-three-phase-measurements', '三相电压电流表', 460, 270, add => {
    add('text', 24, 58, 90, 24, {text: '相别', stroke: '#64748b'});
    add('text', 138, 58, 140, 24, {text: '电压 / kV', stroke: '#64748b'});
    add('text', 304, 58, 134, 24, {text: '电流 / A', stroke: '#64748b'});
    for (const [index, phase, color] of [[0, 'A', '#b45309'], [1, 'B', '#15803d'], [2, 'C', '#be123c']]) {
      const y = 91 + index * 48;
      add('roundRectangle', 18, y, 424, 42, {fill: '#f8fafc', stroke: '#e2e8f0', strokeWidth: 1, cornerRadius: 12});
      add('text', 34, y + 6, 72, 30, {text: `${phase} 相`, stroke: color});
      add('value', 138, y + 4, 144, 32, {text: '— kV', bindingSlot: slot(`voltage-${phase.toLowerCase()}`, `${phase} 相电压`, 'value', 'kV', 2)});
      add('value', 304, y + 4, 132, 32, {text: '— A', bindingSlot: slot(`current-${phase.toLowerCase()}`, `${phase} 相电流`, 'value', 'A', 1)});
    }
    add('text', 24, 240, 412, 20, {text: '6 个独立量测槽 · 各相保留独立数据质量', stroke: '#64748b'});
  }),
  stockComponent('component-feeder-comparison', '馈线负荷对比', 520, 320, add => {
    for (let index = 0; index < 4; index++) {
      const x = 30 + index * 124, key = `feeder-${index + 1}`, label = `${index + 1} 号馈线`;
      add('comparisonColumn', x, 69, 84, 188, {text: '— %', range: {minimum: 0, maximum: 100},
        bindingSlot: slot(key, `${label}负载率`, 'value', '%', 1)});
      add('text', x - 8, 267, 100, 24, {text: label});
    }
    add('text', 22, 294, 474, 20, {text: '统一量程 0～100% · 未绑定显示占位', stroke: '#64748b'});
  }),
  stockComponent('component-network-overview', '厂站与间隔导航', 540, 332, add => {
    add('stationNode', 178, 56, 180, 78, {text: '厂站', fill: '#f8fafc', bindingSlot: slot('station', '厂站状态', 'state', '', 0)});
    add('tieLine', 115, 134, 306, 76, {text: '', rotation: 180});
    add('deviceNode', 35, 210, 160, 78, {text: '保护装置', fill: '#f8fafc', bindingSlot: slot('device', '装置状态', 'state', '', 0)});
    add('bayNode', 336, 210, 166, 78, {text: '馈线间隔', fill: '#f8fafc', bindingSlot: slot('bay', '间隔状态', 'state', '', 0)});
    wire(add, 115, 172, 0, 38);
    wire(add, 421, 172, 0, 38);
    add('text', 22, 303, 498, 20, {text: '插入后 Alt 点击节点，可配置当前工程内画面跳转', stroke: '#64748b'});
  }),
  stockComponent('component-transformer-temperature', '主变温度与挂牌', 450, 304, add => {
    add('thermometer', 28, 66, 88, 186, {text: '— °C', range: {minimum: -20, maximum: 120}, zones: {warning: 80, danger: 100},
      bindingSlot: slot('oil-temperature', '主变油温', 'value', '°C', 1)});
    add('text', 140, 65, 276, 23, {text: '绕组温度', stroke: '#64748b'});
    add('dialGauge', 140, 96, 166, 137, {text: '— °C', range: {minimum: -20, maximum: 160}, zones: {warning: 110, danger: 130},
      bindingSlot: slot('winding-temperature', '绕组温度', 'value', '°C', 1)});
    add('tagMaintenance', 138, 244, 138, 42, {text: '检修', fill: '#fff7ed', bindingSlot: slot('maintenance', '检修状态', 'state', '', 0)});
    add('tagBlocked', 291, 244, 138, 42, {text: '闭锁', fill: '#fef2f2', bindingSlot: slot('blocked', '闭锁状态', 'state', '', 0)});
  }),
  stockComponent('component-water-level-flow', '水位与流向监测', 390, 282, add => {
    add('liquidLevel', 24, 65, 130, 179, {text: '— %', range: {minimum: 0, maximum: 100}, zones: {warning: 70, danger: 90},
      bindingSlot: slot('water-level', '液位', 'value', '%', 1)});
    add('text', 176, 76, 190, 26, {text: '管路流量', stroke: '#64748b'});
    add('value', 176, 112, 190, 40, {text: '— m³/h', bindingSlot: slot('flow', '管路流量', 'value', 'm³/h', 1)});
    add('flowLine', 176, 164, 190, 36, {text: '', flow: {mode: 'value', animated: true},
      bindingSlot: slot('flow', '管路流量', 'value', 'm³/h', 1)});
    add('text', 22, 252, 346, 20, {text: '流向由绑定值正负决定 · 质量失效时未知', stroke: '#64748b'});
  }),
]);
