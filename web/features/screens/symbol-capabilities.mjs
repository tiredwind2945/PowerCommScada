import {isometricSymbols} from './isometric/catalog.mjs';
import {stationSymbols} from './station/catalog.mjs';

// Editing policy is owned by the built-in library, never by imported scene fields.
// Saved appearance fields remain readable so existing engineering scenes keep their look.
const fixedKinds = new Set([
  ...isometricSymbols.map(symbol => symbol.kind),
  ...stationSymbols.filter(symbol => symbol.category === 'fire').map(symbol => symbol.kind),
  'image',
]);
const simple = Object.freeze({appearance: 'simple', colorEditable: true,
  lineWidthEditable: true, rotationEditable: true, aspectLocked: false});
const complex = Object.freeze({appearance: 'complex', colorEditable: false,
  lineWidthEditable: false, rotationEditable: false, aspectLocked: true});
const fixedPanel = Object.freeze({...complex, aspectLocked:false});
const gradientKinds = new Set(['rectangle', 'roundRectangle', 'polygon', 'ellipse']);

export function getSymbolCapabilities(elementOrKind) {
  const kind = typeof elementOrKind === 'string' ? elementOrKind : elementOrKind?.kind;
  if (elementOrKind?.panel) return fixedPanel;
  return fixedKinds.has(kind) ? complex : simple;
}

/** Only capabilities shared by every member are offered in a mixed selection. */
export function selectionCapabilities(elements) {
  const capabilities = elements.map(getSymbolCapabilities);
  const appearances = new Set(capabilities.map(item => item.appearance));
  return {appearance: appearances.size > 1 ? 'mixed' : capabilities[0]?.appearance || null,
    colorEditable: capabilities.length > 0 && capabilities.every(item => item.colorEditable),
    lineWidthEditable: capabilities.length > 0 && capabilities.every(item => item.lineWidthEditable),
    rotationEditable: capabilities.length > 0 && capabilities.every(item => item.rotationEditable),
    aspectLocked: capabilities.some(item => item.aspectLocked)};
}

export function canEditElementProperty(element, key, value) {
  const capabilities = getSymbolCapabilities(element);
  if (key === 'stroke' || key === 'fill') return capabilities.colorEditable;
  if (key === 'fillGradient') return capabilities.colorEditable && gradientKinds.has(element?.kind);
  if (key === 'strokeWidth') return capabilities.lineWidthEditable;
  // Legacy rotated illustrations keep their saved pose, with an explicit recovery to zero.
  if (key === 'rotation') return capabilities.rotationEditable || value === 0;
  return true;
}
