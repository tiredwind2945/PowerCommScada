import catalog from '../../../contracts/screens/v1/terminals.json' with {type: 'json'};

const terminals = new Map(Object.entries(catalog.terminals));
const validElement = element => typeof element?.id === 'string' && element.id.length > 0
  && [element.x, element.y, element.width, element.height, element.rotation].every(Number.isFinite)
  && element.width > 0 && element.height > 0;

// Terminal coordinates and the SVG transform use the same box center, including after resizing.
function toWorld(element, u, v) {
  const angle = ((element.rotation % 360 + 360) % 360) * Math.PI / 180;
  const dx = (u - .5) * element.width, dy = (v - .5) * element.height;
  const x = element.x + element.width / 2 + dx * Math.cos(angle) - dy * Math.sin(angle);
  const y = element.y + element.height / 2 + dx * Math.sin(angle) + dy * Math.cos(angle);
  return Number.isFinite(x) && Number.isFinite(y) ? {x, y} : null;
}

export function terminalPosition(element, number) {
  if (!validElement(element) || !Number.isInteger(number)) return null;
  const position = terminals.get(element.kind)?.[number];
  return position ? toWorld(element, ...position) : null;
}

export function busbarPosition(element, ratio) {
  if (!validElement(element) || element.kind !== 'busbar' || !Number.isFinite(ratio) || ratio < 0 || ratio > 1)
    return null;
  return toWorld(element, ratio, .5);
}

export function drawiconTerminalPositions(element) {
  const definition = terminals.get(element?.kind);
  if (!definition || !validElement(element)) return [];
  const result = [];
  for (const [key, [u, v]] of Object.entries(definition)) {
    const point = toWorld(element, u, v);
    if (point) result.push({...point, elementId: element.id, number: Number(key)});
  }
  return result;
}

export const monitoringTerminalPositions = drawiconTerminalPositions;

// Orthogonal projection onto the finite, possibly rotated, busbar centerline.
function busbarCandidate(element, point) {
  const start = busbarPosition(element, 0), end = busbarPosition(element, 1);
  if (!start || !end) return [];
  const dx = end.x - start.x, dy = end.y - start.y;
  const t = ((point.x - start.x) * dx + (point.y - start.y) * dy) / (dx * dx + dy * dy);
  const busRatio = Math.max(0, Math.min(1, t));
  const snap = busbarPosition(element, busRatio);
  return snap ? [{...snap, elementId: element.id, busRatio}] : [];
}

/** Nearest visible connection terminal, measured in scene units rather than grid or screen pixels. */
export function nearestDrawiconTerminal(scene, point, radius = 12) {
  if (!Array.isArray(scene?.elements) || !Number.isFinite(point?.x) || !Number.isFinite(point?.y)
    || !Number.isFinite(radius) || radius <= 0) return null;
  let nearest = null;
  for (const element of scene.elements) {
    const candidates = element?.kind === 'busbar' ? busbarCandidate(element, point) : drawiconTerminalPositions(element);
    for (const terminal of candidates) {
      const distance = Math.hypot(terminal.x - point.x, terminal.y - point.y);
      if (nearest && Math.abs(terminal.x - nearest.x) <= 1e-5 && Math.abs(terminal.y - nearest.y) <= 1e-5) {
        nearest.ambiguous = true;
        continue;
      }
      if (distance > radius || (nearest && distance >= nearest.distance)) continue;
      nearest = {...terminal, distance};
    }
  }
  return nearest;
}
