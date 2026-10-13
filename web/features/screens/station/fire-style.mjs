// Housing colours identify the device, rather than an inferred alarm state.
export const fireStyles = Object.freeze({
  scSmokeDetector: Object.freeze({base: '#f7fbff', accent: '#4b8cf2', edge: '#9bafc8', shade: '#d9e7f7', highlight: '#ffffff', dark: '#28445f', lens: '#7894b2'}),
  scHeatDetector: Object.freeze({base: '#fffcf5', accent: '#f2b45b', edge: '#c5b59f', shade: '#f9ead2', highlight: '#ffffff', dark: '#765b3a', lens: '#b79a72'}),
  scFlameDetector: Object.freeze({base: '#ffdfc8', accent: '#f39869', edge: '#c3a89b', shade: '#ffd0ad', highlight: '#ffffff', dark: '#273f55', lens: '#779cb8'}),
  scAspiratingDetector: Object.freeze({base: '#f6fbfc', accent: '#41b5b0', edge: '#9abac1', shade: '#dbeeee', highlight: '#ffffff', dark: '#284f61', lens: '#76a2aa', screen: '#c5e0e6'}),
  scManualCallPoint: Object.freeze({base: '#f37979', accent: '#cd525e', edge: '#d5858d', shade: '#fde6e5', highlight: '#ffffff', dark: '#9a4d59', lens: '#b17a82', glass: '#fff7f6'}),
  scSounderBeacon: Object.freeze({base: '#f8fbff', accent: '#ed8388', edge: '#b0bbc9', shade: '#e1e9f2', highlight: '#ffffff', dark: '#557085', lens: '#879bac'}),
  scFirePanel: Object.freeze({base: '#f3f7fc', accent: '#5d8fc7', edge: '#a7b8cb', shade: '#dce6f1', highlight: '#ffffff', dark: '#2b435d', lens: '#7894b0', screen: '#c2d6e9'}),
  scFireZone: Object.freeze({base: '#f5fbfa', accent: '#42aaa8', edge: '#9bbfbe', shade: '#cce5e3', highlight: '#ffffff', dark: '#3b6a72', lens: '#83aaa9'}),
});

// Defaults saved by the preceding illustration set follow the new palette.
// Any other explicitly edited fill or outline remains the user's choice.
const legacyFireStyles = Object.freeze({
  scSmokeDetector: Object.freeze({base: '#f8fafc', edge: '#486071'}),
  scHeatDetector: Object.freeze({base: '#fffaf2', edge: '#705947'}),
  scFlameDetector: Object.freeze({base: '#dc8e3b', edge: '#70523d'}),
  scAspiratingDetector: Object.freeze({base: '#f5faf9', edge: '#425e69'}),
  scManualCallPoint: Object.freeze({base: '#cf484a', edge: '#7c3a45'}),
  scSounderBeacon: Object.freeze({base: '#edf0f3', edge: '#596371'}),
  scFirePanel: Object.freeze({base: '#35485b', edge: '#293d50'}),
  scFireZone: Object.freeze({base: '#f4f9f8', edge: '#526d78'}),
});

const neutralStrokes = new Set(['#64748b']);
const gray = hex => {
  const match = /^#([\da-f]{6})$/i.exec(hex);
  if (!match) return hex;
  const value = Number.parseInt(match[1], 16);
  const level = Math.round(((value >> 16) * .2126 + ((value >> 8) & 255) * .7152 + (value & 255) * .0722) * .72 + 58);
  return '#' + Math.min(235, level).toString(16).padStart(2, '0').repeat(3);
};

export function resolveFireStyle({kind, p = {}, element = {}, state}) {
  const defaults = fireStyles[kind];
  if (!defaults) return null;
  const legacy = legacyFireStyles[kind];
  const style = {...defaults};
  const customStroke = element.stroke?.toLowerCase();
  const customFill = element.fill?.toLowerCase();
  if (customStroke && !neutralStrokes.has(customStroke) && customStroke !== legacy.edge && customStroke !== defaults.edge) style.edge = element.stroke;
  // The first sensor set inherited pink from its category; it was not an edit.
  if (customFill && customFill !== '#fff1f2' && customFill !== legacy.base && customFill !== defaults.base) style.base = element.fill;
  const observed = p.observed ?? Boolean(element.binding);
  const unavailable = observed && state?.status !== 'current';
  if (unavailable) {
    for (const key of Object.keys(style)) style[key] = gray(style[key]);
    style.edge = p.unknown || '#64748b';
  }
  return style;
}
