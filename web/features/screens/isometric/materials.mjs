// Built-in material colours identify equipment parts, never a live operating state.
const definitions = {
  isoPowerTransformer: ['#b8d0e1', '#648fb7', '#cbb69d'],
  isoDryTransformer: ['#dbe5ed', '#b77d55', '#d3bfaa'],
  isoStationTransformer: ['#b9d5d3', '#4f9b9b', '#cbb8a3'],
  isoCircuitBreaker: ['#d8e4eb', '#6d91b5', '#d1bca3'],
  isoDisconnector: ['#d1dce6', '#59999c', '#c7b29c'],
  isoEarthingSwitch: ['#d0dce4', '#638e90', '#c7b29c'],
  isoCurrentTransformer: ['#c2d9d9', '#5f939f', '#cbb9a2'],
  isoVoltageTransformer: ['#d3d9e7', '#8882b4', '#ccbca8'],
  isoCvt: ['#ccdce7', '#668ead', '#c9b79e'],
  isoSurgeArrester: ['#d5e1e7', '#6c969b', '#c2b59f'],
  isoInsulator: ['#dce5e9', '#7f99ad', '#c2b099'],
  isoCapacitorBank: ['#d2e2e6', '#6caaac', '#cbbda9'],
  isoReactor: ['#d4dce5', '#bf875b', '#cbb9a1'],
  isoArcSuppressionCoil: ['#b9d3d6', '#5f9d9d', '#c6b199'],
  isoGisBay: ['#c9d9e3', '#719db7', '#c6b6a0'],
  isoBusDuct: ['#d3dfe8', '#779bbf', '#c8bba9'],
  isoSwitchgear: ['#e0e9f0', '#6899bc', '#cbbba7'],
  isoRingMainUnit: ['#dce9e9', '#4faaa5', '#cbbba7'],
  isoLowVoltageCabinet: ['#e2e9ee', '#688eae', '#cbbba7'],
  isoProtectionPanel: ['#e2e6ef', '#8b8ebf', '#cbbba7'],
  isoControlPanel: ['#dee9ef', '#629fb7', '#cbbba7'],
  isoDcCharger: ['#e2eceb', '#57a19c', '#cbbba7'],
  isoBatteryBank: ['#607d99', '#719aa9', '#cbbba7'],
  isoUps: ['#e3e7f0', '#8d91ba', '#cbbba7'],
  isoCommunicationCabinet: ['#dce8ed', '#4c9aab', '#cbbba7'],
  isoCoolingFan: ['#cfdee7', '#6b9fbc', '#cbbba7'],
  isoWaterPump: ['#93bbc9', '#5793aa', '#cbbba7'],
  isoAirConditioner: ['#e2ebef', '#70a8b5', '#cbbba7'],
  isoDieselGenerator: ['#acc8c0', '#648f80', '#cbbba7'],
  isoWaterTank: ['#cedfe8', '#69a1bc', '#cbbba7'],
  isoValve: ['#afc7d9', '#7399b8', '#cbbba7'],
  isoCamera: ['#e4ebef', '#79a8b9', '#cbbba7'],
  isoFireCabinet: ['#dd8c87', '#c76c6c', '#cbbba7'],
  isoLightingPole: ['#d8e3ea', '#8ba7bd', '#cbbba7'],
  isoDoor: ['#ccd9e5', '#7699b3', '#cbbba7'],
  isoBuilding: ['#e3e7e9', '#6e98b9', '#cbbba7'],
  isoFence: ['#94b1a3', '#689ea9', '#cbbba7'],
  isoCableTrench: ['#dce2e7', '#8eabbd', '#cbbba7'],
  isoGantry: ['#c7d7e3', '#7d9eb5', '#c6b29b'],
  isoOilPit: ['#dce3e5', '#759895', '#cbbba7'],
};
const materialOverrides = {
  isoFence: {frameFront: '#56718a', frameSide: '#3f5b74', frameTop: '#a3bacb'},
  isoLightingPole: {glassFront: '#c9b99b', glassSide: '#a9997d', glassTop: '#ebe2d3'},
  isoValve: {accentFront: '#c89968', accentSide: '#a87d56', accentTop: '#e8c39f'},
};

export function mixMaterial(color, target, ratio) {
  if (color === 'none') return 'none';
  const input = /^#[0-9a-f]{6}$/i.test(color) ? color : '#dbe5f1';
  const channel = i => Math.round(parseInt(input.slice(i, i + 2), 16) * (1 - ratio)
    + parseInt(target.slice(i, i + 2), 16) * ratio).toString(16).padStart(2, '0');
  return `#${channel(1)}${channel(3)}${channel(5)}`;
}

export const isometricMaterials = Object.freeze(Object.fromEntries(Object.entries(definitions).map(([kind, [front, accent, insulator]]) => {
  const values = {front, side: mixMaterial(front, '#536c86', .25), top: mixMaterial(front, '#ffffff', .5),
    line: '#7d91a7', edge: '#7d91a7', lineWidth: 1.05, dark: '#3d566e', detail: '#7692aa',
    accent, accentFront: accent, accentSide: mixMaterial(accent, '#425b76', .3), accentTop: mixMaterial(accent, '#ffffff', .5),
    frameFront: '#8ea6ba', frameSide: '#6b849c', frameTop: '#c4d3df',
    panelFront: '#34566f', panelSide: '#29465d', panelTop: '#66899f',
    copperFront: '#cd9462', copperSide: '#a7754e', copperTop: '#ebc29c',
    glassFront: '#3d6b84', glassSide: '#2d506a', glassTop: '#8fb6c9',
    concreteFront: '#d4dfe6', concreteSide: '#b2c2ce', concreteTop: '#eef3f6',
    insulator, insulatorDark: mixMaterial(insulator, '#6f6459', .35), materialRole: 'shell',
    ...materialOverrides[kind]};
  return [kind, Object.freeze(values)];
})));

/** New and previously saved library defaults adopt the current device palette. */
export function resolveIsometricPalette(element) {
  const defaults = isometricMaterials[element.kind];
  if (!defaults) return null;
  const palette = {...defaults};
  const fill = element.fill?.toLowerCase(), stroke = element.stroke?.toLowerCase();
  const previousFill = element.kind === 'isoFireCabinet' ? '#b77a73' : '#dbe5f1';
  if (fill && fill !== previousFill && fill !== defaults.front) {
    palette.front = element.fill;
    palette.side = mixMaterial(element.fill, '#536c86', .25);
    palette.top = mixMaterial(element.fill, '#ffffff', .5);
  }
  if (stroke && stroke !== '#64748b') palette.line = element.stroke;
  palette.lineWidth = Math.max(0, (element.strokeWidth ?? 2) * .525);
  return palette;
}

/** Alternate material surfaces retain explicit legacy outline edits. */
export function materialPalette(palette, role) {
  const front = palette[`${role}Front`] ?? palette.front;
  const side = palette[`${role}Side`] ?? palette.side;
  const top = palette[`${role}Top`] ?? palette.top;
  return {...palette, front, side, top, dark: side, materialRole: role};
}
