import {isometricSymbolMap} from './isometric/catalog.mjs';
import {stationSymbolMap} from './station/catalog.mjs';
import {statusRoles, statusRoleKeys} from './state-config.mjs';

// These are editor suggestions, not runtime capabilities or schema restrictions.
// Any configured role remains editable, including roles saved by older editors.
const sensor = ['alarm', 'maintenance', 'blocked'];
const monitored = ['alarm', 'maintenance'];
const operated = ['local', 'blocked', 'maintenance', 'alarm'];
const breaker = ['trip', 'storedEnergy', ...operated];
const truck = ['racking', 'earthing', ...breaker];
const explicit = new Map([
  ...['scWithdrawableBreaker', 'drawiconTruckSwitch', 'isoSwitchgear'].map(kind => [kind, truck]),
  ...['breaker', 'drawiconSwitch', 'drawiconBusTieSwitch', 'isoCircuitBreaker'].map(kind => [kind, breaker]),
  ['isoRingMainUnit', ['earthing', 'trip', ...operated]],
  ['isoLowVoltageCabinet', ['trip', ...operated]],
  ['scThreePositionSwitch', ['earthing', ...operated]],
  ...['disconnector', 'earthingSwitch', 'loadSwitch', 'drawiconDisconnector', 'drawiconEarthSwitch',
    'isoDisconnector', 'isoEarthingSwitch', 'scTapChanger', 'scAts', 'scSts', 'scStaticBypass',
    'scCoolingGroup', 'isoCoolingFan', 'isoWaterPump', 'isoAirConditioner', 'isoValve', 'isoLightingPole']
    .map(kind => [kind, operated]),
  ...['generator', 'motor', 'isoDieselGenerator'].map(kind => [kind, ['trip', ...operated]]),
  ...['relay', 'scProtectionIed', 'isoProtectionPanel'].map(kind => [kind, ['trip', 'blocked', 'maintenance', 'alarm']]),
  ['scSoftPlate', ['blocked', 'maintenance', 'alarm']],
  ['isoFireCabinet', ['maintenance']],
  ['isoGantry', ['maintenance']],
  ...['isoCamera', 'isoDoor', 'isoFence'].map(kind => [kind, sensor]),
  ...['stationNode', 'deviceNode', 'bayNode', 'isoControlPanel'].map(kind => [kind, monitored]),
]);
const baseEquipment = new Set(['transformer', 'threeWindingTransformer', 'currentTransformer', 'voltageTransformer',
  'capacitor', 'reactor', 'surgeArrester', 'battery', 'acSource', 'dcSource', 'fuse']);
const drawiconEquipment = new Set(['drawiconYY', 'drawiconYD', 'drawiconDD', 'drawiconYYD', 'drawiconAutotransformer',
  'drawiconPT1', 'drawiconPT5', 'drawiconCapacitorStar', 'drawiconCapacitorDelta', 'drawiconSeriesCapacitor',
  'drawiconSeriesReactor', 'drawiconArcSuppressionCoil', 'drawiconLoad']);
const knownRoles = new Set(statusRoleKeys);
const rolesByKey = new Map(statusRoles.map(role => [role.key, role]));

export function defaultEquipmentStatusRoleKeys(kind) {
  if (explicit.has(kind)) return [...explicit.get(kind)];
  const station = stationSymbolMap.get(kind);
  if (station) {
    if (['environment', 'fire', 'security', 'condition'].includes(station.category)) return [...sensor];
    if (station.category === 'process') return [...operated];
    return [...monitored];
  }
  if (isometricSymbolMap.has(kind) || baseEquipment.has(kind) || drawiconEquipment.has(kind)) return [...monitored];
  // Labels, geometry and display-only meters have no equipment flags by default.
  return [];
}

export function equipmentStatusRoleChoices(element, addedKeys = []) {
  const keys = new Set(defaultEquipmentStatusRoleKeys(element?.kind));
  for (const key of statusRoleKeys) if (element?.statusBindings?.[key]) keys.add(key);
  for (const key of addedKeys) if (knownRoles.has(key)) keys.add(key);
  return {
    visible: [...keys].map(key => rolesByKey.get(key)),
    available: statusRoles.filter(role => !keys.has(role.key)),
  };
}

export function statusRoleMeaningKeys(role) {
  return role === 'racking' ? ['rackedIn', 'test', 'rackedOut']
    : role === 'earthing' ? ['earthed', 'open'] : ['active', 'inactive'];
}
