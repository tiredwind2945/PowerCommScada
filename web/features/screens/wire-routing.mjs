import {elementBounds} from './geometry.mjs';
import {anchorPosition, sameWireAnchor} from './wire-anchors.mjs';
import catalog from '../../../contracts/screens/v1/terminals.json' with {type:'json'};

// Costs use scene units. A bend costs 16 extra units to discourage tiny zigzags.
const turn = 16, axisLimit = 160, visitLimit = 60000;
const distance = (a, b) => Math.abs(a.x - b.x) + Math.abs(a.y - b.y);
const same = (a, b) => a.x === b.x && a.y === b.y;
const axis = (a, b) => a.y === b.y ? 0 : 1;
const inside = (p, box) => p.x >= box.left && p.x <= box.right && p.y >= box.top && p.y <= box.bottom;
const fail = message => {throw new Error(message);};

function decoration(element, box, scene, hosts) {
  if (element.kind === 'wire') return true;
  if (element.equipmentId || element.binding || element.bindingSlot || element.statusBindings) return false;
  if (element.kind === 'text') return !element.text?.trim();
  if (!['rectangle','roundRectangle','image','polygon'].includes(element.kind)) return false;
  // A long, rotated object can have a page-sized bounding box while still
  // representing an obstacle. Recognise only actual page-aligned backgrounds.
  if (element.rotation % 90 !== 0) return false;
  if (box.width >= scene.width * .8 && box.height >= scene.height * .8
      && inside({x:scene.width/2, y:scene.height/2}, box)) return true;
  if (element.stroke === 'none' && (Math.min(box.width, box.height) <= 4
      || (box.width >= scene.width * .9 && (box.top <= 0 || box.bottom >= scene.height)))) return true;
  // A thin frame behind a whole device is a panel, not an obstacle between its pins.
  return ['rectangle','roundRectangle'].includes(element.kind) && element.strokeWidth <= 1
    && hosts.some(host => box.left < host.left && box.right > host.right && box.top < host.top && box.bottom > host.bottom);
}

// Work in the wire's original coordinates to preserve fractional endpoints exactly.
function obstacles(scene, wire, clearance, hosts) {
  const result = [];
  for (const element of scene.elements) {
    if (element.kind === 'wire') continue;
    const box = elementBounds(element);
    if (decoration(element, box, scene, hosts)) continue;
    result.push({id:element.id, left:box.left - wire.x - clearance, right:box.right - wire.x + clearance,
      top:box.top - wire.y - clearance, bottom:box.bottom - wire.y + clearance});
  }
  return result;
}

// Touching an expanded edge is allowed. A lead may traverse its own host only.
function clear(a, b, boxes, first, last) {
  const x0 = Math.min(a.x,b.x), x1 = Math.max(a.x,b.x), y0 = Math.min(a.y,b.y), y1 = Math.max(a.y,b.y);
  return !boxes.some(box => box !== first && box !== last
    && x0 < box.right && x1 > box.left && y0 < box.bottom && y1 > box.top);
}

const right = {x:1,y:0}, left = {x:-1,y:0}, down = {x:0,y:1}, up = {x:0,y:-1};
function directions(element, anchor) {
  if (element.kind === 'junction') return [right, left, down, up];
  const bus = element.kind === 'busbar';
  const [u,v] = bus ? [0.5,1] : catalog.terminals[element.kind][anchor.terminal];
  const alongX = Math.abs(u - .5) > Math.abs(v - .5);
  const local = alongX ? (u < .5 ? 180 : 0) : (v < .5 ? -90 : 90);
  const index = Math.round((element.rotation + local + 720) / 90) % 4;
  const compass = [right, down, left, up];
  // A bus end can continue along its axis to a tie breaker. T-line arms
  // also accept a perpendicular approach, as in the dual-bus template.
  if (bus) {
    const candidates = [compass[index], compass[(index + 2) % 4]];
    if (anchor.busRatio === 0) candidates.push(compass[(index + 1) % 4]);
    if (anchor.busRatio === 1) candidates.push(compass[(index + 3) % 4]);
    return candidates;
  }
  if (element.kind === 'tieLine' && alongX)
    return [compass[index], compass[(index + 1) % 4], compass[(index + 3) % 4]];
  return [compass[index]];
}

function endpoint(point, anchor, target, wire, boxes, bounds) {
  if (!anchor) return {point, exits:clear(point, point, boxes) ? [point] : []};
  const position = anchorPosition(target, anchor);
  if (!position || Math.abs(position.x - wire.x - point.x) > 1e-5 || Math.abs(position.y - wire.y - point.y) > 1e-5)
    fail('连线端点与关联接点不一致，请先修复端点。');
  const host = boxes.find(box => box.id === target.id);
  const normals = directions(target, anchor);
  const exits = normals.map(normal => ({
    x:normal.x ? (normal.x > 0 ? Math.max(host.right, point.x + 1) : Math.min(host.left, point.x - 1)) : point.x,
    y:normal.y ? (normal.y > 0 ? Math.max(host.bottom, point.y + 1) : Math.min(host.top, point.y - 1)) : point.y,
  })).filter(exit => inside(exit, bounds) && clear(point, exit, boxes, host));
  return {point, host, normals, exits};
}

function faces(from, to) {
  return !from.normals || from.normals.some(n => n.x * (to.point.x - from.point.x) + n.y * (to.point.y - from.point.y) > 0);
}

// Mark every intersecting edge, including obstacles whose sides were omitted
// from a dense grid. The limit can rule out a route, never admit a crossing.
function blockEdges(xs, ys, boxes) {
  const nx = xs.length, ny = ys.length;
  const horizontal = new Uint8Array(nx * ny), vertical = new Uint8Array(nx * ny);
  function bound(values, key, strict) {
    let lo = 0, hi = values.length;
    while (lo < hi) {
      const mid = (lo + hi) >> 1;
      if (values[mid] < key || (strict && values[mid] === key)) lo = mid + 1;
      else hi = mid;
    }
    return lo;
  }
  for (const box of boxes) {
    const x0 = bound(xs, box.left, true), x1 = bound(xs, box.right, false);
    const y0 = bound(ys, box.top, true), y1 = bound(ys, box.bottom, false);
    for (let y = y0; y < y1; y++) horizontal.fill(1, y * nx + Math.max(0, x0 - 1), y * nx + x1);
    for (let y = Math.max(0, y0 - 1); y < Math.min(ny - 1, y1); y++) vertical.fill(1, y * nx + x0, y * nx + x1);
  }
  return {horizontal, vertical};
}

function gridFor(pins, bounds, boxes) {
  const x = new Set([bounds.left,bounds.right]), y = new Set([bounds.top,bounds.bottom]);
  for (const p of pins) {x.add(p.x); y.add(p.y);}
  const minX = Math.min(...pins.map(p => p.x)), maxX = Math.max(...pins.map(p => p.x));
  const minY = Math.min(...pins.map(p => p.y)), maxY = Math.max(...pins.map(p => p.y));
  const rank = box => Math.max(0, minX - box.right, box.left - maxX) + Math.max(0, minY - box.bottom, box.top - maxY);
  for (const box of [...boxes].sort((a,b) => rank(a) - rank(b))) {
    for (const v of [box.left,box.right]) if (x.size < axisLimit && v > bounds.left && v < bounds.right) x.add(v);
    for (const v of [box.top,box.bottom]) if (y.size < axisLimit && v > bounds.top && v < bounds.bottom) y.add(v);
  }
  const xs = [...x].sort((a,b) => a-b), ys = [...y].sort((a,b) => a-b);
  return {xs, ys, ...blockEdges(xs, ys, boxes), visits:0};
}

function push(heap, item) {
  let index = heap.length;
  while (index) {
    const parent = (index - 1) >> 1;
    if (heap[parent].score <= item.score) break;
    heap[index] = heap[parent];
    index = parent;
  }
  heap[index] = item;
}

function pop(heap) {
  const first = heap[0], item = heap.pop();
  if (!heap.length) return first;
  let index = 0;
  while (index * 2 + 1 < heap.length) {
    let child = index * 2 + 1;
    if (child + 1 < heap.length && heap[child + 1].score < heap[child].score) child++;
    if (item.score <= heap[child].score) break;
    heap[index] = heap[child];
    index = child;
  }
  heap[index] = item;
  return first;
}

// A* keeps separate horizontal and vertical arrival costs. All allowed exits
// participate in one search, including both sides of a bus and four sides of a junction.
function search(grid, start, end) {
  const {xs,ys,horizontal,vertical} = grid, nx = xs.length, ny = ys.length;
  const cell = p => ys.indexOf(p.y) * nx + xs.indexOf(p.x);
  const point = i => ({x:xs[i % nx], y:ys[Math.floor(i / nx)]});
  const cost = new Float64Array(nx * ny * 2).fill(Infinity);
  const previous = new Int32Array(cost.length);
  const goals = new Map(end.exits.map(p => [cell(p), p]));
  const heap = [];
  let best = Infinity, last = -1;
  function offer(i, dir, g, parent) {
    const state = i * 2 + dir;
    if (cost[state] <= g) return;
    cost[state] = g;
    previous[state] = parent;
    push(heap, {state, g, score:g + distance(point(i), end.point)});
  }
  for (const exit of start.exits) {
    offer(cell(exit), axis(start.point, exit), distance(start.point, exit), -1);
    if (!start.host) offer(cell(exit), 1, 0, -1);
  }
  while (heap.length) {
    const {state, score, g} = pop(heap);
    if (score >= best) break;
    if (g !== cost[state]) continue;
    if (++grid.visits > visitLimit) fail('绕线路径过于复杂，请分段绘制或减少折点。');
    const i = state >> 1, dir = state & 1, x = i % nx, y = Math.floor(i / nx);
    if (goals.has(i)) {
      const total = score + (end.host && axis(goals.get(i), end.point) !== dir ? turn : 0);
      if (total < best) {best = total; last = state;}
    }
    const h = g + (dir === 0 ? 0 : turn), v = g + (dir === 1 ? 0 : turn);
    if (x && !horizontal[i-1]) offer(i-1, 0, h + (xs[x]-xs[x-1]), state);
    if (x+1 < nx && !horizontal[i]) offer(i+1, 0, h + (xs[x+1]-xs[x]), state);
    if (y && !vertical[i-nx]) offer(i-nx, 1, v + (ys[y]-ys[y-1]), state);
    if (y+1 < ny && !vertical[i]) offer(i+nx, 1, v + (ys[y+1]-ys[y]), state);
  }
  if (last < 0) fail('画布内找不到满足净距的通路，请调整图元位置或减小净距。');
  const path = [];
  while (last >= 0) {path.push(point(last >> 1)); last = previous[last];}
  return path.reverse();
}

function simplify(points) {
  const result = [];
  for (const p of points) {
    const a = result.at(-2), b = result.at(-1);
    if (b && same(b, p)) continue;
    if (a && ((a.x === b.x && b.x === p.x && (b.y-a.y)*(p.y-b.y) > 0)
      || (a.y === b.y && b.y === p.y && (b.x-a.x)*(p.x-b.x) > 0))) result.pop();
    result.push(p);
  }
  return result;
}

export function routeWire(scene, wire, {clearance = 8, keepBends = false} = {}) {
  if (!Array.isArray(scene?.elements) || scene.elements.length > 2000
      || ![scene.width,scene.height].every(n => Number.isFinite(n) && n > 0 && n <= 10000))
    fail('画布尺寸无效或图元超过 2000 个。');
  if (wire?.kind !== 'wire' || wire.rotation !== 0) fail('只能整理旋转角为 0° 的连线。');
  if (scene.elements.length === 2000 && !scene.elements.some(e => e.id === wire.id))
    fail('新增连线后将超过 2000 个图元。');
  if (!Number.isFinite(clearance) || clearance < 0 || clearance > 10000) fail('净距须为 0～10000 之间的数值。');
  if (!Array.isArray(wire.points) || wire.points.length < 2 || wire.points.length > 128)
    fail('连线需要 2～128 个坐标点。');
  const first = wire.points[0], last = wire.points.at(-1);
  const bounds = {left:-wire.x, top:-wire.y, right:scene.width-wire.x, bottom:scene.height-wire.y};
  const wanted = keepBends ? wire.points : [first, last];
  if (wanted.some(p => !p || !Number.isFinite(p.x) || !Number.isFinite(p.y) || !inside(p, bounds)))
    fail('端点或保留折点超出画布，请先移回画布内。');
  const pins = wanted.filter((p,i) => !i || !same(wanted[i-1], p));
  if (same(first, last) || sameWireAnchor(wire.startAnchor, wire.endAnchor)) fail('连线两端不能重合。');
  const startTarget = wire.startAnchor && scene.elements.find(e => e.id === wire.startAnchor.elementId);
  const endTarget = wire.endAnchor && scene.elements.find(e => e.id === wire.endAnchor.elementId);
  const boxes = obstacles(scene, wire, clearance, [startTarget,endTarget].filter(Boolean).map(elementBounds));
  const stops = pins.map((p,i) => i === 0 ? endpoint(p,wire.startAnchor,startTarget,wire,boxes,bounds)
    : i === pins.length-1 ? endpoint(p,wire.endAnchor,endTarget,wire,boxes,bounds)
      : endpoint(p,null,null,wire,boxes,bounds));
  let grid;
  const points = [];
  for (let i = 1; i < stops.length; i++) {
    const a = stops[i-1], b = stops[i];
    if (same(a.point, b.point)) continue;
    let path;
    if ((a.point.x === b.point.x || a.point.y === b.point.y) && faces(a,b) && faces(b,a)
        && clear(a.point, b.point, boxes, a.host, b.host)) {
      path = [a.point,b.point];
    } else {
      if (!a.exits.length || !b.exits.length) fail('端子引出方向、端点或保留折点被遮挡，请调整位置或净距。');
      grid ??= gridFor(stops.flatMap(s => s.exits), bounds, boxes);
      path = simplify([a.point, ...search(grid,a,b), b.point]);
    }
    points.push(...path.slice(points.length ? 1 : 0));
    if (points.length > 128) fail('避障后连线超过 128 个坐标点，请分段绘制。');
  }
  const xs = points.map(p => p.x), ys = points.map(p => p.y);
  if (points.some(p => Math.abs(p.x) > 100000 || Math.abs(p.y) > 100000)) fail('避障后坐标超出场景范围。');
  return {...wire, points:points.map(({x,y}) => ({x,y})),
    width:Math.max(1, Math.max(...xs)-Math.min(...xs)), height:Math.max(1, Math.max(...ys)-Math.min(...ys))};
}
