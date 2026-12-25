import {stationSymbolMap} from './station/catalog.mjs';
import {validateScene} from './model.mjs';
import {monitoringSymbolMap, monitoringRangeKinds, monitoringZoneKinds} from './monitoring-catalog.mjs';
import {isometricSymbolMap} from './isometric/catalog.mjs';

const rangeKinds = new Set(['bar', 'gauge', ...monitoringRangeKinds]);
const fieldKinds = {range: rangeKinds, flow: new Set(['flowLine']), zones: new Set(monitoringZoneKinds),
  arc: new Set(['arc']), cornerRadius: new Set(['roundRectangle']), points: new Set(['polygon'])};
const contactKinds = new Set(['breaker', 'disconnector', 'earthingSwitch', 'loadSwitch', 'drawiconSwitch',
  'drawiconDisconnector', 'drawiconEarthSwitch', 'drawiconTruckSwitch', 'drawiconBusTieSwitch']);

/** Kind-specific fields never leak into an unrelated member of a multiple selection. */
export function updateMonitoringProperty(scene, ids, key, value) {
  const allowed = fieldKinds[key];
  if (!allowed) throw new RangeError('未知监控图元属性。');
  const selected = new Set(ids);
  const next = {...scene, elements: scene.elements.map(element => {
    if (!selected.has(element.id) || !allowed.has(element.kind)) return element;
    const changed = {...element};
    if (key === 'zones' && value === null) delete changed.zones;
    else changed[key] = structuredClone(value);
    return changed;
  })};
  const errors = validateScene(next);
  if (errors.length) throw new RangeError(errors.slice(0, 3).join('；'));
  return next;
}

/** Numeric meters and flows bind as values; non-contact symbols never guess switch semantics. */
export function defaultElementBinding(element, point, nodeId) {
  const symbol = stationSymbolMap.get(element.kind) || monitoringSymbolMap.get(element.kind);
  const property = symbol?.bindingProperty || (element.electrical?.role === 'source' || element.panel?.type === 'history' || ['value', 'bar', 'gauge', 'trend'].includes(element.kind) ? 'value' : 'state');
  const generic = (!!symbol && !symbol.contact) || (isometricSymbolMap.has(element.kind) && !isometricSymbolMap.get(element.kind).contact)
    || (!!element.bindingSlot && !contactKinds.has(element.kind) && !isometricSymbolMap.get(element.kind)?.contact);
  const result = {pointId: point.pointId, nodeId, property, unit: point.unit || '', decimals: 2,
    states: property === 'value' ? [] : [
      {value: 'true', color: generic ? '#1768e8' : '#dc2626', label: generic ? '是' : '合闸'},
      {value: 'false', color: generic ? '#64748b' : '#16a34a', label: generic ? '否' : '分闸'},
      {value: 'on', color: generic ? '#1768e8' : '#dc2626', label: generic ? '是' : '合闸'},
      {value: 'off', color: generic ? '#64748b' : '#16a34a', label: generic ? '否' : '分闸'},
    ]};
  if (stationSymbolMap.get(element.kind)?.contact) {
    for (const state of result.states) state.meaning = ['true', 'on'].includes(state.value) ? 'closed' : 'open';
  }
  return result;
}
