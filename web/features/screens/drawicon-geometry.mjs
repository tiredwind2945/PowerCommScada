import {drawiconCatalog} from './assets/drawicon-catalog.mjs';

const finite = value => typeof value === 'number' && Number.isFinite(value);
const symbols = new Map(drawiconCatalog.symbols.map(symbol => [symbol.kind, symbol]));
const fixedTerminals = new Map([
  ['arrowLine', [[0, .5], [1, .5]]], ['flowLine', [[0, .5], [1, .5]]],
  ['feederLine', [[.5, 0], [.5, 1]]], ['tieLine', [[0, .5], [1, .5], [.5, 1]]],
  ...['stationNode', 'deviceNode', 'bayNode'].map(kind => [kind, [[.5, 0], [1, .5], [.5, 1], [0, .5]]]),
]);

/** Fixed monitoring symbols use the same explicit, numbered terminals as electrical symbols. */
export function monitoringTerminalPositions(element) {
  const terminals = fixedTerminals.get(element?.kind);
  if (!terminals || typeof element.id !== 'string' || !element.id
    || ![element.x, element.y, element.width, element.height, element.rotation].every(finite)
    || element.width <= 0 || element.height <= 0) return [];
  const angle = element.rotation * Math.PI / 180, cos = Math.cos(angle), sin = Math.sin(angle);
  return terminals.map(([u, v], index) => {
    const dx = (u - .5) * element.width, dy = (v - .5) * element.height;
    return {x: element.x + element.width / 2 + dx * cos - dy * sin,
      y: element.y + element.height / 2 + dx * sin + dy * cos, elementId: element.id, number: index + 1};
  });
}

/** World coordinates for builtin drawicon connection terminals. No scene or topology mutation. */
export function drawiconTerminalPositions(element) {
  if (fixedTerminals.has(element?.kind)) return monitoringTerminalPositions(element);
  const symbol = symbols.get(element?.kind);
  const box = symbol?.viewBox;
  if (!symbol || !box || typeof element.id !== 'string' || !element.id
    || ![element.x, element.y, element.width, element.height, element.rotation,
      box.x, box.y, box.width, box.height].every(finite)
    || element.width <= 0 || element.height <= 0 || box.width <= 0 || box.height <= 0
    || !Array.isArray(symbol.terminals)) return [];

  const angle = ((element.rotation % 360 + 360) % 360) * Math.PI / 180;
  const cos = Math.cos(angle), sin = Math.sin(angle);
  const halfWidth = element.width / 2, halfHeight = element.height / 2;
  const positions = [];
  for (const terminal of symbol.terminals) {
    if (!terminal || terminal.center !== false || !finite(terminal.x) || !finite(terminal.y)
      || !Number.isInteger(terminal.number) || terminal.number < 0) continue;
    const localX = (terminal.x - box.x) / box.width * element.width - halfWidth;
    const localY = (terminal.y - box.y) / box.height * element.height - halfHeight;
    const x = element.x + halfWidth + localX * cos - localY * sin;
    const y = element.y + halfHeight + localX * sin + localY * cos;
    if (!finite(x) || !finite(y)) continue;
    positions.push({x, y, elementId: element.id, number: terminal.number});
  }
  return positions;
}

/** Nearest visible connection terminal, measured in scene units rather than grid or screen pixels. */
export function nearestDrawiconTerminal(scene, point, radius = 12) {
  if (!Array.isArray(scene?.elements) || !finite(point?.x) || !finite(point?.y)
    || !finite(radius) || radius <= 0) return null;
  let nearest = null;
  for (const element of scene.elements) {
    if (element?.kind === 'wire') continue;
    for (const terminal of drawiconTerminalPositions(element)) {
      const distance = Math.hypot(terminal.x - point.x, terminal.y - point.y);
      if (!finite(distance) || distance > radius || (nearest && distance >= nearest.distance)) continue;
      nearest = {...terminal, distance};
    }
  }
  return nearest;
}
