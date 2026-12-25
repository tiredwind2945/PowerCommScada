import {busbarPosition, terminalPosition} from './drawicon-geometry.mjs';

const ends = ['startAnchor', 'endAnchor'];
const close = (a, b) => Math.abs(a - b) <= 1e-5;
const near = (a, b) => close(a.x, b.x) && close(a.y, b.y);

export function anchorPosition(element, anchor) {
  if (!element || !anchor || typeof anchor !== 'object' || Array.isArray(anchor)
    || !Object.hasOwn(anchor, 'elementId') || anchor.elementId !== element.id || Object.keys(anchor).length !== 2)
    return null;
  if (Object.hasOwn(anchor, 'terminal')) return terminalPosition(element, anchor.terminal);
  if (Object.hasOwn(anchor, 'busRatio')) return busbarPosition(element, anchor.busRatio);
  return null;
}

export function sameWireAnchor(a, b) {
  return !!a && !!b && a.elementId === b.elementId && a.terminal === b.terminal && a.busRatio === b.busRatio;
}

/** Validate only within this scene or component. Coincident coordinates never create references. */
export function validateWireAnchors(elements, error) {
  if (!Array.isArray(elements) || elements.length > 2000) return;
  const targets = new Map(elements.map(element => [element?.id, element]));
  for (const [index, wire] of elements.entries()) {
    if (!wire || !ends.some(key => Object.hasOwn(wire, key))) continue;
    const path = 'elements[' + index + ']';
    if (wire.kind !== 'wire' || wire.rotation !== 0) {
      error(path, '仅旋转角为 0° 的连线可关联端子');
      continue;
    }
    for (const key of ends) {
      if (!Object.hasOwn(wire, key)) continue;
      const anchor = wire[key];
      const target = anchorPosition(targets.get(anchor?.elementId), anchor);
      const point = Array.isArray(wire.points) && wire.points.at(key === 'startAnchor' ? 0 : -1);
      if (!target) error(path + '.' + key, '连接目标、端子编号或母线位置无效');
      else if (!point || ![wire.x, wire.y, point.x, point.y].every(Number.isFinite)
        || !near({x: wire.x + point.x, y: wire.y + point.y}, target))
        error(path + '.' + key, '线端与所关联端子的位置不一致');
    }
    if (sameWireAnchor(wire.startAnchor, wire.endAnchor)) error(path, '连线两端不能指向同一接点');
  }
}

/** Only carry references that remain inside the selection. Targets may follow a wire in layer order. */
export function remapWireAnchors(element, idMap) {
  if (!element.startAnchor && !element.endAnchor) return element;
  const copy = {...element};
  for (const key of ends) {
    if (!element[key]) continue;
    const elementId = idMap.get(element[key].elementId);
    if (elementId) copy[key] = {...element[key], elementId};
    else delete copy[key];
  }
  return copy;
}

const shifted = (point, delta) => ({x: point.x + delta.x, y: point.y + delta.y});
const offset = (point, base) => ({x: point.x - base.x, y: point.y - base.y});

// Preserve the existing approach direction and interior bends. When both devices move
// together, translate the entire route even if the wire itself was outside the selection.
export function reshapeWire(wire, start, end) {
  const first = wire.points[0], last = wire.points.at(-1);
  const from = start ? offset(start, wire) : first;
  const to = end ? offset(end, wire) : last;
  if (near(first, from) && near(last, to)) return wire;
  const delta = offset(from, first);
  let points;
  if (near(delta, offset(to, last))) {
    points = wire.points.map(point => shifted(point, delta));
    points[0] = from;
    points[points.length - 1] = to;
  } else {
    // A previous drag may have collapsed two elbows onto the same horizontal or vertical run.
    points = wire.points.filter((p, i, all) => !i || !near(p, all[i - 1])).filter((p, i, all) => {
      const a = all[i - 1], b = all[i + 1];
      if (!a || !b) return true;
      if (close(a.x, p.x) && close(p.x, b.x)) return (p.y - a.y) * (p.y - b.y) > 0;
      if (close(a.y, p.y) && close(p.y, b.y)) return (p.x - a.x) * (p.x - b.x) > 0;
      return true;
    });
    if (points.length <= 2) {
      points = [from, to];
      const horizontal = close(first.y, last.y);
      if ((horizontal || close(first.x, last.x)) && !close(from.x, to.x) && !close(from.y, to.y)) {
        if (wire.startAnchor && wire.endAnchor) {
          const x = (from.x + to.x) / 2, y = (from.y + to.y) / 2;
          points.splice(1, 0, ...(horizontal
            ? [{x, y: from.y}, {x, y: to.y}] : [{x: from.x, y}, {x: to.x, y}]));
        } else {
          const firstHorizontal = near(first, from) ? !horizontal : horizontal;
          points.splice(1, 0, firstHorizontal ? {x: to.x, y: from.y} : {x: from.x, y: to.y});
        }
      }
    } else {
      const n = points.length - 1;
      const second = points[1], penultimate = points[n - 1];
      if (close(first.y, second.y)) points[1] = {...second, y: from.y};
      else if (close(first.x, second.x)) points[1] = {...second, x: from.x};
      if (close(last.y, penultimate.y)) points[n - 1] = {...points[n - 1], y: to.y};
      else if (close(last.x, penultimate.x)) points[n - 1] = {...points[n - 1], x: to.x};
      points[0] = from;
      points[n] = to;
    }
  }
  const width = Math.max(1, Math.max(...points.map(p => p.x)) - Math.min(...points.map(p => p.x)));
  const height = Math.max(1, Math.max(...points.map(p => p.y)) - Math.min(...points.map(p => p.y)));
  if (width > 10000 || height > 10000 || points.some(p => Math.abs(p.x) > 100000 || Math.abs(p.y) > 100000)) return null;
  return {...wire, points, width, height};
}

/** Apply to an edit only. Imports must validate their saved coordinates without silent correction. */
export function syncWireAnchors(scene, fallback = scene) {
  if (!scene.elements.some(e => e.startAnchor || e.endAnchor)) return scene;
  const targets = new Map(scene.elements.map(e => [e.id, e]));
  const elements = [];
  for (const wire of scene.elements) {
    if (!wire.startAnchor && !wire.endAnchor) {
      elements.push(wire);
      continue;
    }
    const resolve = anchor => anchor && anchorPosition(targets.get(anchor.elementId), anchor);
    const next = reshapeWire(wire, resolve(wire.startAnchor), resolve(wire.endAnchor));
    if (!next) return fallback;
    elements.push(next);
  }
  return {...scene, elements};
}
