import {routeWire} from './wire-routing.mjs';
import {validateScene} from './model.mjs';
import {semanticEqual} from './common-selection-value.mjs';
import {protectedEditError} from './drawing-layers.mjs';

export function lineSegments(wire) {
  return wire.points.slice(1).map((end, i) => {
    const start = wire.points[i];
    return {index:i, x:wire.x + start.x, y:wire.y + start.y,
      dx:end.x - start.x, dy:end.y - start.y, length:Math.hypot(end.x - start.x, end.y - start.y)};
  }).filter(s => s.length > 1e-5);
}

// At crossings, ask for an explicit selection instead of cutting the topmost wire.
export function segmentAt(wire, point) {
  if (wire.rotation !== 0) return null;
  let match = null;
  for (const {index,x,y,dx,dy,length} of lineSegments(wire)) {
    const ratio = Math.min(1, Math.max(0, ((point.x-x)*dx + (point.y-y)*dy) / (length*length)));
    const distance = Math.hypot(x + dx*ratio - point.x, y + dy*ratio - point.y);
    if (!match || distance < match.distance) match = {id:wire.id, segment:index, ratio, distance};
  }
  return match;
}

export function wireDropTarget(canvas, point, radius) {
  let match;
  for (const wire of canvas.elements) {
    if (wire.kind !== 'wire') continue;
    const target = segmentAt(wire, point);
    if (!target || target.distance > radius) continue;
    if (match) throw new Error('落点附近有多条线，请单独选中目标连线后再操作。');
    match = target;
  }
  return match;
}

export function checkWireEdit(scene, next, layers) {
  const issue = protectedEditError(scene, next, layers) || validateScene(next)[0];
  if (issue) throw new Error(issue);
}

// Yield between expensive routes. All wires see the same original obstacles.
// On failure or cancellation no partial proposal is returned.
export async function routeSelection(scene, ids, layers, options, signal, onProgress) {
  const selected = new Set(ids);
  const wires = scene.elements.filter(e => e.kind === 'wire' && selected.has(e.id));
  if (!wires.length || wires.length !== selected.size) throw new Error('请重新选择需要整理的导线。');
  if (wires.some(e => layers.protectedIds.has(e.id))) throw new Error('选区含受保护连线，请先显示并解锁相关图层。');
  const changes = new Map();
  let tick = performance.now();
  const numbers = new Map(scene.elements.filter(e => e.kind === 'wire').map((e,i) => [e.id, i+1]));
  for (const [index, wire] of wires.entries()) {
    signal?.throwIfAborted();
    try {
      const next = routeWire(scene, wire, options);
      if (!semanticEqual(wire, next)) changes.set(wire.id, next);
    } catch (error) {
      throw new Error('线 ' + numbers.get(wire.id) + '（' + Math.round(wire.x) + '，' + Math.round(wire.y) + '）' + error.message);
    }
    if (performance.now() - tick > 12 && index < wires.length - 1) {
      onProgress?.(index+1);
      await new Promise(resolve => setTimeout(resolve, 0));
      tick = performance.now();
    }
  }
  signal?.throwIfAborted();
  const next = {...scene, elements:scene.elements.map(e => changes.get(e.id) ?? e)};
  checkWireEdit(scene, next, layers);
  return {scene:next, wireIds:ids, changed:changes.size};
}

// On pointer release only replan connections whose endpoints actually moved. A plain
// drawing stroke or an unrelated hand-routed line should never be rewritten by a drag.
export function routeMovedEnds(before, after, layers) {
  const old = new Map(before.elements.map(e => [e.id,e]));
  const moved = (a,b) => Math.abs(a.x-b.x) > 1e-5 || Math.abs(a.y-b.y) > 1e-5;
  const end = (e,i) => ({x:e.x+e.points.at(i).x, y:e.y+e.points.at(i).y});
  const elements = after.elements.map(wire => {
    if (wire.kind !== 'wire' || (!wire.startAnchor && !wire.endAnchor)) return wire;
    const prev = old.get(wire.id);
    if (wire === prev || !prev || ![0,-1].some(i => moved(end(wire,i), end(prev,i)))) return wire;
    return routeWire(after,wire);
  });
  const next = {...after,elements};
  checkWireEdit(before,next,layers);
  return next;
}
