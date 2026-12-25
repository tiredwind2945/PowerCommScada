import {anchorPosition, sameWireAnchor} from './wire-anchors.mjs';
import {nearestDrawiconTerminal} from './drawicon-geometry.mjs';

// Only an explicit snap or a known template connection creates a reference.
export function snappedEndpoint(hit) {
  if (hit.ambiguous) return {x: hit.x, y: hit.y, ambiguous: true};
  const anchor = {elementId: hit.elementId};
  if (hit.busRatio !== undefined) anchor.busRatio = hit.busRatio;
  else anchor.terminal = hit.number;
  return {x: hit.x, y: hit.y, anchor};
}

// Preview and stored paths share their bends. Give connected vertical devices a short
// straight lead on each side of the bend, especially when leaving a horizontal bus.
export function wireBends(start, end) {
  if (Math.abs(end.x - start.x) <= 1e-8 || Math.abs(end.y - start.y) <= 1e-8) return [];
  if (start.anchor && end.anchor) {
    const y = (start.y + end.y) / 2;
    return [{x: start.x, y}, {x: end.x, y}];
  }
  return [{x: end.x, y: start.y}];
}

export function wirePath(start, end) {
  const dx = end.x - start.x, dy = end.y - start.y;
  if (sameWireAnchor(start.anchor, end.anchor) || Math.hypot(dx, dy) <= 1e-5)
    throw new RangeError('连线两端重合，请选择不同的接点。');
  if (Math.abs(dx) > 10000 || Math.abs(dy) > 10000) throw new RangeError('连线跨度超过画布上限。');
  return {x: start.x, y: start.y, width: Math.max(1, Math.abs(dx)), height: Math.max(1, Math.abs(dy)),
    points: [{x: 0, y: 0}, ...wireBends(start, end).map(p => ({x: p.x - start.x, y: p.y - start.y})), {x: dx, y: dy}],
    ...(start.anchor ? {startAnchor: start.anchor} : {}), ...(end.anchor ? {endAnchor: end.anchor} : {})};
}

// A bus tap uses its normalized distance along the centerline. Other pins have stable numbers.
function port(element, index) {
  const anchor = element.kind === 'busbar' ? {elementId: element.id, busRatio: index} : {elementId: element.id, terminal: index};
  const position = anchorPosition(element, anchor);
  if (!position) throw new RangeError('模板接点未定义');
  return {...position, anchor};
}

export function connectPorts(from, start, to, end) {
  return wirePath(port(from, start), port(to, end));
}

export const wireEnds = [['startAnchor', '起点'], ['endAnchor', '终点']];

export function wireEndPosition(wire, key) {
  const p = wire.points.at(key === 'startAnchor' ? 0 : -1);
  const angle = wire.rotation * Math.PI / 180;
  const dx = p.x - wire.width / 2, dy = p.y - wire.height / 2;
  return {x: wire.x + wire.width / 2 + dx * Math.cos(angle) - dy * Math.sin(angle),
    y: wire.y + wire.height / 2 + dx * Math.sin(angle) + dy * Math.cos(angle)};
}

// The inspector can offer exact geometric matches on old drawings, but never chooses between
// multiple coincident pins or writes a reference without the user's explicit selection.
export function connectionChoices(scene, wire, key) {
  if (wire.rotation !== 0 || wire[key]) return [];
  const opposite = key === 'startAnchor' ? wire.endAnchor : wire.startAnchor;
  const point = wireEndPosition(wire, key);
  const choices = [];
  for (const element of scene.elements) {
    const hit = nearestDrawiconTerminal({elements: [element]}, point, 1e-5);
    if (hit) {
      const {anchor} = snappedEndpoint(hit);
      if (!sameWireAnchor(anchor, opposite)) choices.push(anchor);
    }
  }
  return choices;
}

export function inspectWiring(scene) {
  const items = new Map(scene.elements.map(e => [e.id, e]));
  const wires = scene.elements.filter(e => e.kind === 'wire');
  const users = new Map(), issues = [], plain = [];
  const junctions = new Map(scene.elements.filter(e => e.kind === 'junction').map(e => [e.id, []]));
  for (const wire of wires) {
    if (!wire.startAnchor && !wire.endAnchor) {
      plain.push(wire);
      continue;
    }
    for (const [key, label] of wireEnds) {
      const anchor = wire[key];
      const report = message => issues.push({wire, key, message: label + message});
      if (!anchor) {report('悬空'); continue;}
      const target = anchorPosition(items.get(anchor.elementId), anchor);
      const point = wireEndPosition(wire, key);
      if (!target || Math.abs(point.x - target.x) > 1e-5 || Math.abs(point.y - target.y) > 1e-5)
        report('与接点不符');
      if (anchor.terminal === undefined) continue;
      if (anchor.terminal === 1 && junctions.has(anchor.elementId)) {
        junctions.get(anchor.elementId).push({wire, key, message: label});
        continue;
      }
      const id = JSON.stringify([anchor.elementId, anchor.terminal]);
      if (!users.has(id)) users.set(id, []);
      users.get(id).push({wire, key, label, terminal: anchor.terminal});
    }
    if (wire.startAnchor && wire.endAnchor && wire.startAnchor.elementId === wire.endAnchor.elementId)
      issues.push({wire, key:'endAnchor', message:'两端接在同一对象上'});
  }
  for (const links of users.values()) if (links.length > 1)
    for (const {wire, key, label, terminal} of links)
      issues.push({wire, key, message: label + ' T' + terminal + ' 共接 ' + links.length + ' 条线'});
  for (const links of junctions.values()) if (links.length === 1)
    issues.push({...links[0], message:links[0].message + '接入的分支节点只连了一条线'});
  return {items, wires, issues, plain, junctions};
}
