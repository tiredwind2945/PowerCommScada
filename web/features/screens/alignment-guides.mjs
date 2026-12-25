import {elementBounds, selectedElementIds, selectionBounds} from './geometry.mjs';
import {moveElements} from './model.mjs';
import {collectorDetailIds} from './collector.mjs';

function axes(box) {
  return {x: [box.left, (box.left + box.right) / 2, box.right],
    y: [box.top, (box.top + box.bottom) / 2, box.bottom]};
}

// Snapshot visible targets at pointer-down. Do not chase a live wire that follows the moving device.
export function alignmentTargets(scene, ids) {
  const moving = new Set(selectedElementIds(scene, ids));
  const details = collectorDetailIds(scene);
  if (!scene.elements.some(e => moving.has(e.id) && e.kind !== 'wire')) return null;
  const source = selectionBounds(scene, ids);
  const targets = scene.elements.filter(e => !moving.has(e.id) && e.kind !== 'wire' && !details.has(e.id))
    .map(e => axes(elementBounds(e)));
  return {moving: axes(source), targets};
}

function closestEdge(snapshot, axis, delta, threshold) {
  let best;
  for (const target of snapshot.targets) {
    for (let i = 0; i < 3; ++i) for (let j = 0; j < 3; ++j) {
      if ((i === 1) !== (j === 1)) continue;
      const shift = target[axis][j] - snapshot.moving[axis][i];
      const gap = Math.abs(shift - delta);
      if (gap <= threshold && (!best || gap < best.gap))
        best = {shift, gap, at: target[axis][j], target};
    }
  }
  return best;
}

export function guidedMove(scene, ids, dx, dy, snap, options, targets, zoom) {
  if (!targets) return {scene: moveElements(scene, ids, dx, dy, snap, options), guides: []};
  const threshold = 5 / Math.max(.05, zoom);
  const x = closestEdge(targets, 'x', dx, threshold), y = closestEdge(targets, 'y', dy, threshold);
  const grid = (edge, delta) => snap ? Math.round((edge + delta) / scene.gridSize) * scene.gridSize - edge : delta;
  const mx = x?.shift ?? grid(targets.moving.x[0], dx), my = y?.shift ?? grid(targets.moving.y[0], dy);
  const next = moveElements(scene, ids, mx, my, false, options);
  const guides = [];
  if (x) guides.push({x1:x.at, x2:x.at, y1:Math.min(x.target.y[0], targets.moving.y[0] + my),
    y2:Math.max(x.target.y[2], targets.moving.y[2] + my)});
  if (y) guides.push({y1:y.at, y2:y.at, x1:Math.min(y.target.x[0], targets.moving.x[0] + mx),
    x2:Math.max(y.target.x[2], targets.moving.x[2] + mx)});
  return {scene: next, guides};
}
