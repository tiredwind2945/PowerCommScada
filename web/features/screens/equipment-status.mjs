import {collectBindings, displayState, validateScene, mappedDiscreteState} from './model.mjs';
import {statusRoles, statusRoleKeys} from './state-config.mjs';

export const readingKey = binding => JSON.stringify([binding?.nodeId, binding?.pointId]);
const freshDiscrete = (binding, reading) => binding?.property === 'state' && reading?.confirmed === true
  && reading.state?.availability === 'current' && reading.state?.point?.quality?.validity === 'good'
  && reading.state.point.quality.freshness === 'fresh' && !reading.state.point.quality.test
  && !reading.state.point.quality.substituted;
const sourceKey = value => value?.kind === 'enumeration' ? value.code : String(value?.value);

/** Enumeration codes need an explicit configured meaning. Analog/text values never become contacts. */
export function discreteMeaning(binding, reading, role = 'contact') {
  if (!freshDiscrete(binding, reading)) return 'unknown';
  const value = reading.state.point.value;
  if (!['singlePoint', 'doublePoint', 'enumeration'].includes(value?.kind)) return 'unknown';
  // Preserve native double-point contradictions, even if a mapping attempts to label them normal.
  if (value.kind === 'doublePoint' && value.value === 'intermediate') return 'intermediate';
  if (value.kind === 'doublePoint' && value.value === 'indeterminate') return 'invalid';
  const mapped = mappedDiscreteState(binding, value);
  if (mapped?.meaning) return mapped.meaning;
  if (binding.states?.some(state => ['open','closed'].includes(state.meaning) && !['intermediate','indeterminate'].includes(state.value))) return 'unknown';
  if (value.kind === 'enumeration' || role === 'racking') return 'unknown';
  const active = value.kind === 'singlePoint' && typeof value.value === 'boolean' ? value.value
    : value.kind === 'doublePoint' && ['on', 'off'].includes(value.value) ? value.value === 'on' : null;
  if (active === null) return 'unknown';
  return role === 'contact' ? active ? 'closed' : 'open'
    : role === 'earthing' ? active ? 'earthed' : 'open' : active ? 'active' : 'inactive';
}

export function stationContactState(element, reading) {
  if (!element.binding) return 'static';
  const meaning = discreteMeaning(element.binding, reading);
  const allowed = ['open', 'closed', 'intermediate', 'invalid', ...(element.kind === 'scThreePositionSwitch' ? ['earthed'] : [])];
  return allowed.includes(meaning) ? meaning : 'unknown';
}

export function equipmentStatuses(element, readings = {}) {
  const statuses = {};
  for (const {key, label} of statusRoles) {
    const binding = element.statusBindings?.[key];
    if (!binding) continue;
    const reading = readings[readingKey(binding)];
    // Auxiliary flags are generic device states, even when their parent is a contact symbol.
    const display = displayState({...element, kind: 'deviceNode', binding}, reading?.state, reading?.confirmed ?? false);
    const meaning = discreteMeaning(binding, reading, key);
    const allowed = key === 'racking' ? ['rackedIn', 'rackedOut', 'test']
      : key === 'earthing' ? ['earthed', 'open'] : ['active', 'inactive'];
    const known = allowed.includes(meaning);
    statuses[key] = {...display, label, meaning, status: known ? 'current' : 'unknown',
      text: known ? display.text : '未知', color: known ? display.color : '#64748b', reading};
  }
  return statuses;
}

/** Every simultaneous quality flag remains visible; badges do not compute alarm state. */
export function equipmentBadges(element, primaryReading, readings = {}) {
  const result = new Map();
  const add = (key, text, color = '#64748b') => result.set(key, {key, text, color});
  const entries = [...(element.binding ? [primaryReading] : []),
    ...Object.values(element.statusBindings || {}).map(binding => readings[readingKey(binding)])];
  if (element.binding || Object.keys(element.statusBindings || {}).length) for (const reading of entries) {
    if (!reading?.state?.point) { add('unknown', '待同步'); continue; }
    const quality = reading.state.point.quality;
    if (!reading.confirmed) add('unknown', '待同步');
    if (reading.state.availability !== 'current' || quality?.freshness === 'stale') add('stale', '陈旧');
    if (!quality || !['good', 'bad', 'suspect'].includes(quality.validity) || quality.freshness === 'unknown') add('unknown', '质量未知');
    if (quality?.validity === 'bad') add('bad', '质量无效');
    if (quality?.validity === 'suspect') add('suspect', '质量可疑');
    if (quality?.test) add('test', '试验数据', '#7c3aed');
    if (quality?.substituted) add('substituted', '替代值', '#b45309');
  }
  return [...result.values()];
}

export function sceneBindingDisplayRows(scene, readings = {}) {
  return collectBindings(scene).map(binding => {
    const match = candidate => candidate?.pointId === binding.pointId && candidate?.nodeId === binding.nodeId;
    const element = scene.elements.find(item => match(item.binding) || Object.values(item.statusBindings || {}).some(match));
    const primary = match(element.binding);
    const actualBinding = primary ? element.binding : Object.values(element.statusBindings || {}).find(match);
    const reading = readings[readingKey(binding)];
    return {binding, element, reading, state: displayState({...element, kind: primary ? element.kind : 'deviceNode', binding: actualBinding}, reading?.state, reading?.confirmed ?? false)};
  });
}

export function updateStatusBinding(scene, elementId, role, binding) {
  if (!statusRoleKeys.includes(role)) throw new RangeError('未知设备组合状态');
  const next = {...scene, elements: scene.elements.map(element => {
    if (element.id !== elementId) return element;
    const statuses = {...element.statusBindings};
    if (binding === null) delete statuses[role];
    else statuses[role] = structuredClone(binding);
    const result = {...element};
    if (Object.keys(statuses).length) result.statusBindings = statuses;
    else delete result.statusBindings;
    return result;
  })};
  const errors = validateScene(next);
  if (errors.length) throw new RangeError(errors.slice(0, 3).join('；'));
  return next;
}

export function defaultStatusBinding(role, point, nodeId) {
  const activeLabel = {earthing: '已接地', trip: '跳闸', storedEnergy: '已储能', local: '就地',
    blocked: '闭锁', maintenance: '检修', alarm: '告警置位'}[role];
  const inactiveLabel = {earthing: '未接地', trip: '未跳闸', storedEnergy: '未储能', local: '远方',
    blocked: '未闭锁', maintenance: '未检修', alarm: '告警未置位'}[role];
  return {pointId: point.pointId, nodeId, property: 'state', unit: '', decimals: 0,
    states: role === 'racking' ? [] : ['true', 'false', 'on', 'off'].map(value => {
      const active = ['true', 'on'].includes(value);
      return {value, label: active ? activeLabel : inactiveLabel,
        color: active ? ['trip', 'alarm', 'blocked'].includes(role) ? '#dc2626' : '#1768e8' : '#64748b',
        meaning: role === 'earthing' ? active ? 'earthed' : 'open' : active ? 'active' : 'inactive'};
    })};
}
