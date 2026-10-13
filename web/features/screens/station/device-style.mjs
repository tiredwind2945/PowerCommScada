// Device housing and material colours are static appearance, not operating state.
const palettes = {
  scClimateSensor: ['#d5f0f2', '#1795a6', '#72a8b1'],
  scWaterLeak: ['#d7ebff', '#408bc7', '#7fa8c2'],
  scSf6Sensor: ['#dbe5fc', '#647cc0', '#8a9fbf'],
  scOxygenSensor: ['#d7eee8', '#309b91', '#83aaa5'],
  scHydrogenSensor: ['#ece1f8', '#9270bb', '#ad95be'],
  scWindSensor: ['#dce9f0', '#448aa6', '#849fb1'],
  scRainSensor: ['#d8edfc', '#3c9ec1', '#7ca4ba'],
  scOilLeak: ['#f8e8c9', '#c49343', '#bca17b'],
  scPressureSensor: ['#e5edf6', '#5e88b9', '#91a7bc'],
  scDoorContact: ['#d9e4ef', '#4a7ca8', '#849eb9'],
  scCardReader: ['#dbe6f1', '#456e9c', '#7e99b5'],
  scInfraredBeam: ['#e8e1f7', '#8870ba', '#a198bb'],
  scMotionDetector: ['#e3ecf6', '#6c95c2', '#90a8bd'],
  scFenceDetector: ['#d8e4ea', '#587f95', '#879eab'],
  scPanicButton: ['#ee9a91', '#cb6a69', '#bd8784'],
  scCamera: ['#e4edf3', '#4789b2', '#8ba4b7'],
  scBatteryCell: ['#7d99b1', '#e0b274', '#6c869d'],
  scRectifier: ['#d9e8f4', '#4b87b8', '#7f9fb8'],
  scInverter: ['#d9edeb', '#419e9b', '#82acae'],
  scStaticBypass: ['#e9e1f4', '#8e79b5', '#a09ab9'],
  scAts: ['#dce9f5', '#5a8dbb', '#8ba5bf'],
  scSts: ['#e4e5f5', '#7f87ba', '#9b9fbc'],
  scInsulationMonitor: ['#d9edea', '#439e98', '#84aaa7'],
  scDcBranchMonitor: ['#dbe7f5', '#5a88bb', '#8ca3bd'],
  scPump: ['#79b3d0', '#397ba4', '#6c98b3'],
  scFan: ['#d6e6ef', '#4d99b3', '#829eae'],
  scValve: ['#9cbcd0', '#c79a60', '#7797ad'],
  scDamper: ['#d0e5eb', '#529ba5', '#85a7af'],
  scAirFilter: ['#e4edf0', '#8cafb7', '#93a6af'],
  scDehumidifier: ['#dcedf1', '#4898b2', '#8ba8b5'],
  scHeater: ['#f5e4cf', '#c99157', '#b7a08a'],
  scHeatExchanger: ['#d3e9eb', '#4e9fa3', '#88a9ad'],
};

const mix = (color, target, ratio) => '#' + [1, 3, 5].map(index =>
  Math.round(parseInt(color.slice(index, index + 2), 16) * (1 - ratio)
    + parseInt(target.slice(index, index + 2), 16) * ratio).toString(16).padStart(2, '0')).join('');
export const stationDeviceStyles = Object.freeze(Object.fromEntries(Object.entries(palettes).map(([kind, [base, accent, edge]]) =>
  [kind, Object.freeze({base, accent, edge, shade: mix(base, '#637b91', .22), highlight: mix(base, '#ffffff', .7),
    dark: '#29485f', lens: '#73b9cd', screen: '#c1dde6', metal: '#b2c3d0', copper: '#d1a06c'})])));

const legacyFills = new Set(['#f8fafc', '#eff6ff', '#e2e8f0']);
const legacyStrokes = new Set(['#64748b']);
const validColor = value => typeof value === 'string' && /^#[0-9a-f]{6}$/i.test(value);
const gray = color => {
  if (!validColor(color)) return color;
  const number = Number.parseInt(color.slice(1), 16);
  const level = Math.min(235, Math.round(((number >> 16) * .2126 + ((number >> 8) & 255) * .7152
    + (number & 255) * .0722) * .72 + 58));
  return '#' + level.toString(16).padStart(2, '0').repeat(3);
};

/** Update former built-in neutral defaults without rewriting saved scenes. */
export function resolveStationDeviceStyle({kind, element = {}, state, observed = false, unknown = '#64748b'}) {
  const defaults = stationDeviceStyles[kind];
  if (!defaults) return null;
  const style = {...defaults};
  const fill = element.fill?.toLowerCase(), stroke = element.stroke?.toLowerCase();
  if ((validColor(fill) || fill === 'none') && !legacyFills.has(fill) && fill !== defaults.base) {
    style.base = element.fill;
    if (validColor(fill)) {style.shade = mix(fill, '#637b91', .22);style.highlight = mix(fill, '#ffffff', .7);}
  }
  if (validColor(stroke) && !legacyStrokes.has(stroke) && stroke !== defaults.edge) style.edge = element.stroke;
  if (observed && state?.status !== 'current') {
    for (const key of Object.keys(style)) style[key] = gray(style[key]);
    style.edge = unknown;
  }
  return style;
}
