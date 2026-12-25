import {createElement, validateScene} from './model.mjs';
import {editorLayers} from './drawing-layers.mjs';
import {ScreenEditError} from './editing.mjs';
import {busbarPosition, drawiconTerminalPositions} from './drawicon-geometry.mjs';
import {elementBounds} from './geometry.mjs';
import {twoTerminalSwitches} from './state-config.mjs';

export const insertKinds = Object.freeze([
  'breaker', 'disconnector', 'loadSwitch', 'fuse', 'terminal', 'transformer', 'capacitor', 'reactor',
  'surgeArrester', 'relay', 'battery', 'acSource', 'dcSource', 'drawiconSwitch', 'drawiconDisconnector',
  'drawiconTruckSwitch', 'drawiconBusTieSwitch', 'drawiconYY', 'drawiconYD', 'drawiconDD',
  'drawiconSeriesCapacitor', 'drawiconSeriesReactor',
]);

// Family membership also requires equal pin locations. Numbering may differ between symbol libraries.
const families = [
  twoTerminalSwitches,
  ['earthingSwitch', 'drawiconEarthSwitch'],
  ['transformer', 'drawiconYY', 'drawiconYD', 'drawiconDD'],
  ['acSource', 'dcSource'],
  ['capacitor', 'reactor'],
  ['drawiconSeriesCapacitor', 'drawiconSeriesReactor'],
  ['drawiconCapacitorStar', 'drawiconCapacitorDelta'],
];
const epsilon = 1e-6;
const ends = ['startAnchor', 'endAnchor'];
const near = (p, q) => Math.abs(p.x - q.x) < epsilon && Math.abs(p.y - q.y) < epsilon;
const fail = (code, message) => {throw new ScreenEditError(code, message);};
function valid(scene) {
  const errors = validateScene(scene);
  if (errors.length) throw new ScreenEditError('SCENE_INVALID', '画面未通过校验，' + errors[0], errors);
  return scene;
}
function assertEditable(item, state) {
  if (state.protectedIds.has(item.id)) fail('LAYER_LOCKED', '相关图元或同组成员位于隐藏或锁定层，请先显示并解锁。');
}

export function replacementKinds(element) {
  const family = families.find(kinds => kinds.includes(element?.kind));
  return family ? family.filter(kind => kind !== element.kind) : [];
}

export function replaceDevice(scene, id, kind) {
  const state = editorLayers(valid(scene));
  const device = scene.elements.find(e => e.id === id);
  if (!replacementKinds(device).includes(kind))
    fail('DEVICE_INCOMPATIBLE', '只能换成端子位置和功能兼容的同类图元。');
  assertEditable(device, state);
  const replacement = {...device, kind};
  const pins = drawiconTerminalPositions(replacement);
  const mapping = new Map();
  for (const old of drawiconTerminalPositions(device)) {
    const matches = pins.filter(point => near(old, point));
    if (matches.length !== 1) fail('DEVICE_PIN_CONFLICT', '原端子在新图元上没有唯一对应位置。');
    mapping.set(old.number, matches[0].number);
  }
  const elements = scene.elements.map(e => {
    if (e.id === id) return replacement;
    let result = e;
    for (const key of ends) {
      const anchor = e[key];
      if (anchor?.elementId !== id) continue;
      const terminal = mapping.get(anchor.terminal);
      if (terminal === undefined) fail('DEVICE_PIN_CONFLICT', '换型会丢失已有接线。');
      if (terminal !== anchor.terminal) {
        assertEditable(e, state);
        result = {...result, [key]: {...anchor, terminal}};
      }
    }
    return result;
  });
  return valid({...scene, elements});
}

function wirePoints(e) {
  const angle = e.rotation * Math.PI / 180;
  return e.points.map(p => {
    if (!angle) return {x: e.x + p.x, y: e.y + p.y};
    const x = p.x - e.width / 2, y = p.y - e.height / 2;
    return {x: e.x + e.width / 2 + x * Math.cos(angle) - y * Math.sin(angle),
      y: e.y + e.height / 2 + x * Math.sin(angle) + y * Math.cos(angle)};
  });
}

// Clip a parametric segment against the device box. A dogleg's empty interior is not an obstacle.
function crosses(a, b, box) {
  let enter = 0, exit = 1;
  for (const [axis, min, max] of [['x', box.left, box.right], ['y', box.top, box.bottom]]) {
    const delta = b[axis] - a[axis];
    if (Math.abs(delta) < epsilon) {
      if (a[axis] < min || a[axis] > max) return false;
      continue;
    }
    const p = (min - a[axis]) / delta, q = (max - a[axis]) / delta;
    enter = Math.max(enter, Math.min(p, q));
    exit = Math.min(exit, Math.max(p, q));
    if (enter > exit) return false;
  }
  return true;
}

function checkSpace(scene, device, target, skip) {
  const box = elementBounds(device);
  if (box.left < -epsilon || box.right > scene.width + epsilon || box.top < -epsilon || box.bottom > scene.height + epsilon)
    fail('DEVICE_OUTSIDE', '插入位置超出画布，请调整位置。');
  for (const item of scene.elements) {
    if (item.id === device.id) continue;
    if (item.kind === 'wire' || item.kind === 'busbar') {
      const bus = item.kind === 'busbar';
      const points = bus ? [busbarPosition(item, 0), busbarPosition(item, 1)] : wirePoints(item);
      const padding = Math.max(bus ? 5 : 0, item.strokeWidth) / 2;
      const clearance = {left: box.left - padding, top: box.top - padding,
        right: box.right + padding, bottom: box.bottom + padding};
      for (let i = 0; i < points.length - 1; i++) {
        if (item.id === target.id && skip.includes(i)) continue;
        if (crosses(points[i], points[i + 1], clearance))
          fail('DEVICE_CONFLICT', '插入位置与其他连线或母线相交，请移开后再试。');
      }
    } else {
      const b = elementBounds(item);
      // Template panels and page backgrounds can contain electrical equipment.
      if (item.kind === 'rectangle' && b.left < box.left && b.right > box.right && b.top < box.top && b.bottom > box.bottom)
        continue;
      if (box.left < b.right && box.right > b.left && box.top < b.bottom && box.bottom > b.top)
        fail('DEVICE_CONFLICT', '插入位置已有图元，请选择空白线段。');
    }
  }
}

function placeDevice(source, center, dx, dy, clearance, existing) {
  if (source.kind === 'junction') {
    if (clearance < 8) fail('SEGMENT_SHORT', '节点两侧各需留出至少 8 个单位。');
    return {...source, x: center.x - 5, y: center.y - 5, width: 10, height: 10};
  }
  if (Math.abs(dx) > epsilon && Math.abs(dy) > epsilon)
    fail('SEGMENT_DIAGONAL', '两端设备只能插入水平或垂直线段。');
  const [a, b] = drawiconTerminalPositions({...source, rotation: 0});
  const upright = Math.abs(a.x - b.x) <= epsilon;
  const span = upright ? source.height : source.width;
  const room = (clearance - 6) * 2;
  if (existing && span > room + epsilon)
    fail('SEGMENT_SHORT', '已有设备放不下，请先缩小设备或选择更长的线段。');
  const scale = existing ? 1 : Math.min(1, room / span);
  const width = source.width * scale, height = source.height * scale;
  if (!existing && (Math.min(width, height) < 12 || scale * span < 16))
    fail('SEGMENT_SHORT', '线段过短，请在插入点两侧为设备和引线留出空间。');
  const direction = Math.abs(dx) > epsilon ? dx > 0 ? 0 : 180 : dy > 0 ? 90 : -90;
  const rotation = direction - (upright ? 90 : 0);
  const aligned = existing && (source.rotation - rotation) % 180 === 0;
  return {...source, x: center.x - width / 2, y: center.y - height / 2,
    width, height, rotation: aligned ? source.rotation : rotation};
}

function makePart(source, id, points, key, deviceId, terminal) {
  const x = points[0].x, y = points[0].y;
  const local = points.map(p => ({x: p.x - x, y: p.y - y}));
  const span = axis => Math.max(1, Math.max(...local.map(p => p[axis])) - Math.min(...local.map(p => p[axis])));
  return {...source, id, x, y, width: span('x'), height: span('y'), points: local,
    [key]: {elementId: deviceId, terminal}};
}

/** Split at one chosen segment only. Preserve the first wire ID, both outside ends and all manual bends. */
export function splitWire(scene, wireId, options) {
  const state = editorLayers(valid(scene));
  const wire = scene.elements.find(e => e.id === wireId);
  if (!wire || wire.kind !== 'wire' || wire.rotation !== 0)
    fail('WIRE_INVALID', '请选择旋转角为 0° 的连线。');
  assertEditable(wire, state);
  if (wire.text || ['displayRules', 'binding', 'bindingSlot', 'statusBindings', 'equipmentId', 'linkScreenId'].some(key => Object.hasOwn(wire, key)))
    fail('WIRE_HAS_DATA', '连线含文字、点位、绑定槽、设备或跳转信息，不能直接拆分。');
  const {segment, ratio, deviceId} = options ?? {};
  if (!Number.isInteger(segment) || segment < 0 || segment >= wire.points.length - 1
    || !Number.isFinite(ratio) || ratio < 0 || ratio > 1)
    fail('SEGMENT_INVALID', '请选择有效线段及 0～1 之间的位置。');
  const reuse = deviceId !== undefined && deviceId !== null && deviceId !== '';
  const existing = reuse && scene.elements.find(e => e.id === deviceId);
  const kind = options.kind ?? existing?.kind;
  if (reuse && (!existing || existing.kind !== kind || kind === 'junction'))
    fail('DEVICE_INVALID', '请选择现有的未接线两端设备，并保持其类型。');
  if (kind !== 'junction' && !insertKinds.includes(kind))
    fail('DEVICE_INVALID', '该图元不能插入连线。');
  if (existing) {
    assertEditable(existing, state);
    if (scene.elements.some(e => ends.some(key => e[key]?.elementId === existing.id)))
      fail('DEVICE_CONNECTED', '已有设备的端子已接线，请先断开。');
  }
  if (scene.elements.length + (existing ? 1 : 2) > 2000)
    fail('ELEMENT_LIMIT', '插入后画面将超过 2000 个图元。');

  const points = wirePoints(wire), a = points[segment], b = points[segment + 1];
  const dx = b.x - a.x, dy = b.y - a.y;
  if (Math.hypot(dx, dy) <= epsilon) fail('SEGMENT_SHORT', '请选择有长度的线段。');
  const center = {x: a.x + dx * ratio, y: a.y + dy * ratio};
  const atVertex = kind === 'junction' && (ratio === 0 || ratio === 1);
  const vertex = segment + (ratio === 1 ? 1 : 0);
  const before = points.slice(0, atVertex ? vertex : segment + 1);
  const after = points.slice(atVertex ? vertex + 1 : segment + 1);
  if (!before.length || !after.length) fail('SEGMENT_SHORT', '无法在连线的起点或终点拆分。');
  const distance = p => Math.hypot(p.x - center.x, p.y - center.y);
  const source = existing || {...createElement(kind), layer: wire.layer,
    ...(wire.stroke !== 'none' && {stroke: wire.stroke}),
    ...(wire.groupId && {groupId: wire.groupId}), ...(wire.drawingLayerId && {drawingLayerId: wire.drawingLayerId})};
  const device = placeDevice(source, center, dx, dy, Math.min(distance(before.at(-1)), distance(after[0])), !!existing);
  checkSpace(scene, device, wire, atVertex ? [vertex - 1, vertex] : [segment]);
  const pins = drawiconTerminalPositions(device).sort((p, q) => (p.x - q.x) * dx + (p.y - q.y) * dy);
  const start = pins[0], end = pins.at(-1);
  const first = makePart(wire, wire.id, [...before, start], 'endAnchor', device.id, start.number);
  const second = makePart(wire, createElement('wire').id, [end, ...after], 'startAnchor', device.id, end.number);
  // Only the original segment retains the master member. The added segment is local.
  delete second.componentRef;
  const elements = scene.elements.flatMap(e => e.id === wire.id ? [first, second]
    : e.id === device.id ? [device] : [e]);
  if (!existing) elements.push(device);
  const wireIds = [first.id, second.id];
  return {scene: valid({...scene, elements}), ids: [device.id, ...wireIds], deviceId: device.id, wireIds};
}
