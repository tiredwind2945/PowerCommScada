import {getSymbolCapabilities} from './symbol-capabilities.mjs';

// Geometry operates on scene configuration only; it never reads or writes live point data.
const clamp = (value, min, max) => Math.min(max, Math.max(min, value));
const finite = value => typeof value === 'number' && Number.isFinite(value);
const same = (a, b) => a.x === b.x && a.y === b.y;
const rotatePoint = (point, angle, center) => {
  const rad = angle * Math.PI / 180, cos = Math.cos(rad), sin = Math.sin(rad);
  const x = point.x - center.x, y = point.y - center.y;
  return {x: center.x + x * cos - y * sin, y: center.y + x * sin + y * cos};
};
const rect = (left, top, right, bottom) => ({left, top, right, bottom, x: left, y: top,
  width: right - left, height: bottom - top});

/** Actual world-space AABB, including negative wire coordinates and center rotation. */
export function elementBounds(element) {
  const {x, y, width, height, rotation} = element;
  const center = {x: width / 2, y: height / 2};
  const points = element.kind === 'wire' && element.points?.length ? element.points
    : [{x: 0, y: 0}, {x: width, y: 0}, {x: width, y: height}, {x: 0, y: height}];
  const world = points.map(point => {
    const rotated = rotatePoint(point, rotation || 0, center);
    return {x: x + rotated.x, y: y + rotated.y};
  });
  return rect(Math.min(...world.map(p => p.x)), Math.min(...world.map(p => p.y)),
    Math.max(...world.map(p => p.x)), Math.max(...world.map(p => p.y)));
}

export function selectedElementIds(scene, ids) {
  const selected = new Set(ids);
  const groups = new Set(scene.elements.filter(e => selected.has(e.id) && e.groupId).map(e => e.groupId));
  return scene.elements.filter(e => selected.has(e.id) || (e.groupId && groups.has(e.groupId))).map(e => e.id);
}

export function selectionBounds(scene, ids) {
  const selected = new Set(selectedElementIds(scene, ids));
  const boxes = scene.elements.filter(e => selected.has(e.id)).map(elementBounds);
  if (!boxes.length) return null;
  return rect(Math.min(...boxes.map(b => b.left)), Math.min(...boxes.map(b => b.top)),
    Math.max(...boxes.map(b => b.right)), Math.max(...boxes.map(b => b.bottom)));
}

export function marqueeSelection(scene, area) {
  const left = Math.min(area.x, area.x + area.width), right = Math.max(area.x, area.x + area.width);
  const top = Math.min(area.y, area.y + area.height), bottom = Math.max(area.y, area.y + area.height);
  const intersecting = scene.elements.filter(element => {
    const b = elementBounds(element);
    return b.left <= right && b.right >= left && b.top <= bottom && b.bottom >= top;
  }).map(e => e.id);
  return selectedElementIds(scene, intersecting);
}

export const resizeHandles = Object.freeze(['nw', 'n', 'ne', 'e', 'se', 's', 'sw', 'w']);

/** Keep fixed artwork's current ratio, including a nonstandard ratio in an older scene. */
function resizeLockedElement(element, handle, dx, dy, snapEdge) {
  const horizontal = handle.includes('w') ? -1 : handle.includes('e') ? 1 : 0;
  const vertical = handle.includes('n') ? -1 : handle.includes('s') ? 1 : 0;
  const {x, y, width, height} = element;
  const draggedX = x + (horizontal < 0 ? 0 : width), draggedY = y + (vertical < 0 ? 0 : height);
  const nextWidth = horizontal ? width + horizontal * (snapEdge(draggedX + dx) - draggedX) : width;
  const nextHeight = vertical ? height + vertical * (snapEdge(draggedY + dy) - draggedY) : height;
  // Corner drags follow the pointer's projection onto the permitted diagonal; side
  // drags use their own axis. The opposite corner or opposite side's center stays fixed.
  const sum = width * width + height * height;
  const requestedScale = horizontal && vertical
    ? nextWidth / width * (width * width / sum) + nextHeight / height * (height * height / sum)
    : horizontal ? nextWidth / width : nextHeight / height;
  if (Number.isNaN(requestedScale)) return null;
  const anchorX = x + (horizontal < 0 ? width : horizontal > 0 ? 0 : width / 2);
  const anchorY = y + (vertical < 0 ? height : vertical > 0 ? 0 : height / 2);
  const originX = horizontal < 0 ? 1 : horizontal > 0 ? 0 : .5;
  const originY = vertical < 0 ? 1 : vertical > 0 ? 0 : .5;
  let minimum = Math.max(1 / width, 1 / height), maximum = Math.min(10000 / width, 10000 / height);
  for (const [anchor, span] of [[anchorX, originX * width], [anchorY, originY * height]]) {
    if (!span) continue;
    minimum = Math.max(minimum, (anchor - 100000) / span);
    maximum = Math.min(maximum, (anchor + 100000) / span);
  }
  if (minimum > maximum) return null;
  const scale = clamp(requestedScale, minimum, maximum);
  const resized = {...element, x: clamp(anchorX - originX * width * scale, -100000, 100000),
    y: clamp(anchorY - originY * height * scale, -100000, 100000),
    width: clamp(width * scale, 1, 10000), height: clamp(height * scale, 1, 10000)};
  return [resized.x, resized.y, resized.width, resized.height].every(finite) ? resized : null;
}

/** Drag deltas are relative to the initial scene, in world units. Rotated resizing is disabled. */
export function resizeElement(scene, id, handle, dx, dy, snap = true) {
  const element = scene.elements.find(e => e.id === id);
  if (!element || !resizeHandles.includes(handle) || !finite(dx) || !finite(dy)
    || element.rotation % 360 !== 0) return scene;
  const box = elementBounds(element);
  const grid = scene.gridSize || 1;
  const snapEdge = edge => snap ? Math.round(edge / grid) * grid : edge;
  if (getSymbolCapabilities(element).aspectLocked) {
    const resized = resizeLockedElement(element, handle, dx, dy, snapEdge);
    if (!resized) return scene;
    return {...scene, elements: scene.elements.map(e => e.id === id ? resized : e)};
  }
  let {left, top, right, bottom} = box;
  // Crossing the opposite edge stops at one unit; the graphic never flips unexpectedly.
  if (handle.includes('w')) left = clamp(snapEdge(left + dx), element.kind === 'wire' ? right - 10000 : Math.max(-100000, right - 10000),
    element.kind === 'wire' ? right - 1 : Math.min(100000, right - 1));
  if (handle.includes('e')) right = clamp(snapEdge(right + dx), left + 1, left + 10000);
  if (handle.includes('n')) top = clamp(snapEdge(top + dy), element.kind === 'wire' ? bottom - 10000 : Math.max(-100000, bottom - 10000),
    element.kind === 'wire' ? bottom - 1 : Math.min(100000, bottom - 1));
  if (handle.includes('s')) bottom = clamp(snapEdge(bottom + dy), top + 1, top + 10000);
  let resized;
  if (element.kind === 'wire') {
    const x = clamp(left, -100000, 100000), y = clamp(top, -100000, 100000);
    const points = element.points.map(p => ({
      x: left + (box.width ? (element.x + p.x - box.left) / box.width * (right - left) : 0) - x,
      y: top + (box.height ? (element.y + p.y - box.top) / box.height * (bottom - top) : 0) - y,
    }));
    if (points.some(p => Math.abs(p.x) > 100000 || Math.abs(p.y) > 100000)) return scene;
    // A straight vertical/horizontal wire has no extent in its other axis.
    resized = {...element, x, y, width: Math.max(1, box.width ? right - left : 1),
      height: Math.max(1, box.height ? bottom - top : 1), points};
  } else {
    resized = {...element, x: clamp(left, -100000, 100000), y: clamp(top, -100000, 100000),
      width: right - left, height: bottom - top};
    if (element.kind === 'polygon' && Array.isArray(element.points)) {
      // Keep boundary vertices exact; fractional dimensions must not round one ULP outside the box.
      const scaleCoordinate = (coordinate, previous, next) => coordinate === previous ? next
        : clamp(coordinate / previous * next, 0, next);
      resized.points = element.points.map(point => ({x: scaleCoordinate(point.x, element.width, resized.width),
        y: scaleCoordinate(point.y, element.height, resized.height)}));
    }
  }
  if (resized.width > 10000 || resized.height > 10000) return scene;
  return {...scene, elements: scene.elements.map(e => e.id === id ? resized : e)};
}

/** Move a wire terminal and preserve the direction of its neighboring orthogonal segment. */
export function moveWireEndpoint(scene, id, index, world, snap = true) {
  const e = scene.elements.find(item => item.id === id);
  if (!e || e.kind !== 'wire' || ![0, e.points.length - 1].includes(index)
    || !finite(world?.x) || !finite(world?.y) || e.rotation % 360 !== 0) return scene;
  const grid = scene.gridSize || 1;
  const align = n => snap ? Math.round(n / grid) * grid : n;
  const endpoint = {x: clamp(align(world.x) - e.x, -100000, 100000),
    y: clamp(align(world.y) - e.y, -100000, 100000)};
  const points = e.points.map(p => ({...p}));
  const neighborIndex = index === 0 ? 1 : index - 1;
  const original = points[index], neighbor = points[neighborIndex];
  if (same(original, endpoint)) return scene;
  const horizontal = original.y === neighbor.y, vertical = original.x === neighbor.x;
  points[index] = endpoint;
  if (horizontal || vertical) {
    const bend = horizontal ? {x: neighbor.x, y: endpoint.y} : {x: endpoint.x, y: neighbor.y};
    if (points.length === 2) {
      if (!same(bend, neighbor) && !same(bend, endpoint)) points.splice(1, 0, bend);
    } else points[neighborIndex] = bend;
  }
  if (points.length > 128) return scene;
  const width = Math.max(...points.map(p => p.x)) - Math.min(...points.map(p => p.x));
  const height = Math.max(...points.map(p => p.y)) - Math.min(...points.map(p => p.y));
  if (width > 10000 || height > 10000) return scene;
  const result = {...e, points, width: Math.max(1, width), height: Math.max(1, height)};
  return {...scene, elements: scene.elements.map(item => item.id === id ? result : item)};
}

export function reorderElements(scene, ids, direction) {
  if (!['front', 'back', 'up', 'down'].includes(direction)) throw new RangeError('未知图层方向');
  const selected = new Set(selectedElementIds(scene, ids));
  if (!selected.size) return scene;
  let ordered = scene.elements.map((e, index) => ({e, index}))
    .sort((a, b) => a.e.layer - b.e.layer || a.index - b.index).map(({e}) => e);
  if (direction === 'front') ordered = [...ordered.filter(e => !selected.has(e.id)), ...ordered.filter(e => selected.has(e.id))];
  if (direction === 'back') ordered = [...ordered.filter(e => selected.has(e.id)), ...ordered.filter(e => !selected.has(e.id))];
  if (direction === 'up') for (let i = ordered.length - 2; i >= 0; i--) {
    if (selected.has(ordered[i].id) && !selected.has(ordered[i + 1].id)) [ordered[i], ordered[i + 1]] = [ordered[i + 1], ordered[i]];
  }
  if (direction === 'down') for (let i = 1; i < ordered.length; i++) {
    if (selected.has(ordered[i].id) && !selected.has(ordered[i - 1].id)) [ordered[i], ordered[i - 1]] = [ordered[i - 1], ordered[i]];
  }
  // Normalize instead of repeatedly incrementing layer values past the v1 schema bound.
  return {...scene, elements: ordered.map((e, layer) => ({...e, layer}))};
}

/** Fit the complete configured page. Keep off-page elements from hiding the page itself. */
export function fitZoom(scene, width, height, padding = 40) {
  if (!finite(width) || !finite(height) || width <= 0 || height <= 0
    || !finite(scene?.width) || !finite(scene?.height) || scene.width <= 0 || scene.height <= 0) return 1;
  const inset = finite(padding) ? Math.max(0, padding) : 40;
  return clamp(Math.min(Math.max(1, width - inset * 2) / scene.width,
    Math.max(1, height - inset * 2) / scene.height), .05, 3);
}
