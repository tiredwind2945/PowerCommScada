import {createElement} from './model.mjs';
import {elementBounds} from './geometry.mjs';
import {anchorPosition} from './wire-anchors.mjs';
import {connectPorts} from './wiring.mjs';
import {routeWire} from './wire-routing.mjs';
import {pinCount,primaryWiringErrors} from '../equipment/primary-wiring.mjs';
import {voltageLabel} from './electrical-model.mjs';

const edge = 24, maximum = 10000, spanLimit = maximum - edge * 2;
const conduct = '#344f6c', ink = '#19344f', busInk = '#1c518a';
const names = new Intl.Collator('zh-CN',{numeric:true});
const sum = list => list.reduce((n,v) => n + v.span,0);
const primary = (role,params={}) => ({schemaVersion:1,role,...params});
const fail = message => {throw new Error(message);};

// Project onto the actual finite centreline, even after a manual rotation.
// A rewire to a different bus never inherits the old tap's ratio.
function tapRatio(node,point,previous) {
  const tap = previous?.endAnchor;
  if (tap?.elementId === node.id && Number.isFinite(tap.busRatio)) return tap.busRatio;
  const start = anchorPosition(node,{elementId:node.id,busRatio:0});
  const end = anchorPosition(node,{elementId:node.id,busRatio:1});
  const dx = end.x-start.x, dy = end.y-start.y;
  return Math.max(0,Math.min(1,((point.x-start.x)*dx+(point.y-start.y)*dy)/(dx*dx+dy*dy)));
}

/** The device is always the start, even for a terminal drawn below a bus. */
export function primaryLead(device,terminal,node,elements,previous=null) {
  if (!device?.equipmentId || device.primaryRef?.role !== 'device' ||
      !terminal?.terminalId || !terminal.nodeId || terminal.number > pinCount(device.kind) ||
      terminal.nodeId !== node?.primaryRef?.nodeId || node.primaryRef.role !== 'node' ||
      !['junction','busbar'].includes(node.kind)) fail('请为设备端子指定对应的连接节点。');
  const pin = anchorPosition(device,{elementId:device.id,terminal:terminal.number});
  if (!pin) fail('设备图形缺少模型指定的端子。');
  const end = node.kind === 'busbar' ? tapRatio(node,pin,previous) : 1;
  const path = connectPorts(device,terminal.number,node,end);
  // A projected tap and its aligned pin can differ by a floating-point ULP.
  if (Math.abs(path.points.at(-1).x) < 1e-8) for (const p of path.points) p.x = 0;
  const wire = {...(previous || {...createElement('wire'),stroke:conduct}), ...path,
    equipmentId:device.equipmentId, primaryRef:primary('lead',{nodeId:terminal.nodeId,terminalId:terminal.terminalId})};
  const scene = {width:maximum,height:maximum,elements:elements.filter(e => e.kind !== 'wire' && e.id !== device.id && e.id !== node.id)};
  scene.elements.push(device,node);
  try {
    return routeWire(scene,wire);
  } catch {
    // Crowded existing artwork may need a smaller clearance. Never fall back
    // to an unchecked direct connection through another piece of equipment.
    try {return routeWire(scene,wire,{clearance:2});}
    catch (error) {fail(device.equipmentId+' · '+terminal.name+' 无法接线。'+error.message);}
  }
}

function graph(directory,stationId,issues) {
  const wiring = directory.primaryWiring;
  const inventory = new Map(directory.equipment.map(d => [d.equipmentId,d]));
  const nodes = new Map(), devices = [], links = [];
  for (const node of wiring.nodes) if (node.stationId === stationId) {
    if (nodes.has(node.nodeId)) fail('连接节点 ID 重复。');
    nodes.set(node.nodeId,{node,name:node.name,edges:[],children:[]});
  }
  for (const spec of wiring.devices) {
    const d = inventory.get(spec.equipmentId);
    if (!d) fail('一次设备已不在设备目录，请核对设备标识。');
    if (d.stationId !== stationId) continue;
    devices.push({device:spec,name:d.name,code:d.code || d.name,edges:[],children:[]});
  }
  devices.sort((a,b) => names.compare(a.code,b.code));
  for (const vertex of devices) {
    const open = [];
    for (const terminal of [...vertex.device.terminals].sort((a,b) => a.number-b.number)) {
      if (!terminal.nodeId) {open.push(terminal.name);continue;}
      const node = nodes.get(terminal.nodeId);
      if (!node) fail(vertex.name+' · '+terminal.name+' 引用的节点不存在或属于其他站点。');
      vertex.edges.push({other:node,terminal});
      node.edges.push({other:vertex,terminal});
      links.push({vertex,terminal,node});
    }
    if (open.length) issues.push(vertex.name+' · '+open.join('、')+' 未接线。');
  }
  for (const v of nodes.values()) if (!v.edges.length) issues.push(v.name+' 尚无端子接入。');
  // Anchor each island at its highest-voltage bus, or the busiest junction.
  const roots = [...nodes.values()].sort((a,b) =>
    Number(b.node.kind === 'busbar')-Number(a.node.kind === 'busbar') ||
    b.node.voltageV-a.node.voltageV || b.edges.length-a.edges.length || names.compare(a.name,b.name));
  return {vertices:[...roots,...devices],links};
}

// The spanning tree assigns lanes only. Chords of rings and parallel feeders
// stay in the independent link list and are routed from their real terminals.
function island(root) {
  const order = [root];
  root.level = 0;
  let minLevel = 0, maxLevel = 0;
  for (const parent of order) for (const {other,terminal} of parent.edges) {
    if (other.level !== undefined) continue;
    const side = Math.sign(parent.level) || (other.device.kind === 'generator' || terminal.number > 1 ? -1 : 1);
    other.level = parent.level + side;
    other.flip = !!other.device && other.device.terminals.length > 1 &&
      (side === 1) !== (terminal.number === 1);
    minLevel = Math.min(minLevel,other.level);
    maxLevel = Math.max(maxLevel,other.level);
    parent.children.push(other);
    order.push(other);
  }
  const top = root.children.filter(c => c.level < 0), bottom = root.children.filter(c => c.level > 0);
  for (let i=order.length-1;i>0;i--) order[i].span = Math.max(1,sum(order[i].children));
  root.span = Math.max(1,sum(top),sum(bottom));
  root.column = 0;
  for (const parent of order) {
    const sides = parent === root ? [top,bottom] : [parent.children];
    for (const children of sides) {
      let column = parent.column + (parent.span-sum(children))/2;
      for (const child of children) {
        child.column = column;
        column += child.span;
      }
    }
  }
  return {root,order,minLevel,steps:maxLevel-minLevel};
}

// Keep disconnected station sections separate; pack short islands into rows
// so unconnected symbols neither pile up nor consume one very long bus.
function pack(parts) {
  const columns = Math.max(...parts.map(c => c.root.span));
  const pitch = Math.min(224,Math.floor(spanLimit/columns));
  if (pitch < 150) fail('并列出线过多，无法在画布内保留设备及标签间距。');
  let area = 0;
  for (const p of parts) {
    p.pitch = pitch;
    p.step = Math.min(94,Math.floor((spanLimit-112)/Math.max(p.steps,1)));
    if (p.step < 72) fail('接线层级过深，单线图高度将超过 10000。');
    p.width = p.root.span*pitch;
    p.height = 112+p.steps*p.step;
    area += p.width*p.height;
  }
  const desired = Math.ceil(Math.sqrt(area*1.7)/pitch)*pitch;
  const wrap = Math.min(spanLimit,Math.max(columns*pitch,desired));
  let left = 0, top = 0, rowHeight = 0;
  parts.sort((a,b) => b.height-a.height || b.width-a.width);
  for (const p of parts) {
    if (left+p.width > wrap) {top += rowHeight;left = rowHeight = 0;}
    if (top+p.height > spanLimit) fail('所选站点无法在 10000 × 10000 的画布内排布。');
    p.left = edge + left;
    p.y = edge + top + 56 - p.minLevel*p.step;
    left += p.width;
    rowHeight = Math.max(rowHeight,p.height);
  }
}

export function primaryCaption(text,width,issues) {
  // The existing renderer has a 9 px minimum. Bound even long mixed-script names.
  let label = '', size = 0;
  for (const ch of text) {
    size += ch.codePointAt(0) < 128 ? 6 : 10;
    if (size > width-18) {
      issues.push('图上名称已缩写，请核对“'+text+'”。');
      return label+'…';
    }
    label += ch;
  }
  return label;
}

function drawVertex(v,part,elements,issues) {
  const {left,pitch,y,step} = part;
  const x = left + (v.column+(v.span-1)/2)*pitch + 46;
  const cy = y + v.level*step;
  const node = v.node, kind = node?.kind || v.device.kind;
  const owner = node ? {} : {equipmentId:v.device.equipmentId};
  const role = node ? 'node' : 'device', params = node ? {nodeId:node.nodeId} : {};
  const e = {...createElement(kind),...owner, primaryRef:primary(role,params),stroke:conduct,layer:1};
  e.groupId = 'g-'+e.id;
  let labelX, labelY = cy-14, width, title = v.name;
  if (node) {
    const bus = kind === 'busbar';
    e.electrical = {role:'node',terminal:bus ? 0 : 1,voltageV:node.voltageV};
    if (bus) {
      e.width = (v.span-1)*pitch + 76;
      e.stroke = busInk;
      e.strokeWidth = 5;
      title = voltageLabel(node.voltageV)+' · '+title;
    }
    e.x = x-e.width/2;
    e.y = cy-e.height/2;
    labelX = e.x + e.width + 10;
    width = pitch - (bus ? 102 : 68);
    if (!bus) labelY = cy-25;
  } else {
    const scale = Math.min(1,84/e.height,72/e.width);
    e.width = Math.round(e.width*scale);
    e.height = Math.round(e.height*scale);
    e.rotation = v.flip ? 180 : 0;
    e.y = cy-e.height/2;
    e.x = x-e.width/2;
    // The primary pins of instrument transformers are off-centre.
    if (kind === 'currentTransformer' || kind === 'voltageTransformer')
      e.x += x-anchorPosition(e,{elementId:e.id,terminal:1}).x;
    labelX = e.x+e.width+10;
    width = left+(v.column+(v.span+1)/2)*pitch-8-labelX;
  }
  const text = primaryCaption(title,width,issues);
  const label = {...createElement('text',labelX,labelY),...owner,groupId:e.groupId,
    primaryRef:primary(role+'Label',{...params,baseText:text}),
    layer:2,width,height:!node ? 28 : kind === 'busbar' ? 32 : 22,
    stroke:!node ? ink : kind === 'busbar' ? busInk : '#64748b',text};
  v.element = e;
  elements.push(e,label);
}

/** Pure station view; no catalogue mutation, live reads or guessed contacts. */
export function layoutPrimary(directory,stationId) {
  if (!directory.stations.some(s => s.stationId === stationId)) fail('请先选择一次接线所属站点。');
  const empty = {elements:[],width:1200,height:720,issues:['本站尚未配置一次接线。']};
  if (!directory.primaryWiring) return empty;
  const [error] = primaryWiringErrors(directory);
  if (error) fail(error);
  const elements = [], issues = [];
  const {vertices,links} = graph(directory,stationId,issues);
  if (!vertices.length) return empty;
  if (vertices.length*2 + links.length > 2000) fail('本站一次接线超过 2000 个图元，无法一次成图。');
  const parts = [];
  for (const v of vertices) if (v.level === undefined) parts.push(island(v));
  pack(parts);
  for (const part of parts) for (const v of part.order) drawVertex(v,part,elements,issues);
  const symbols = [...elements];
  for (const {vertex,terminal,node} of links)
    elements.push(primaryLead(vertex.element,terminal,node.element,symbols));
  const boxes = elements.map(elementBounds);
  const dx = Math.max(0,edge-Math.min(...boxes.map(b => b.left)));
  const dy = Math.max(0,edge-Math.min(...boxes.map(b => b.top)));
  const width = Math.max(100,Math.ceil(Math.max(...boxes.map(b => b.right))+edge+dx));
  const height = Math.max(100,Math.ceil(Math.max(...boxes.map(b => b.bottom))+edge+dy));
  if (width > maximum || height > maximum) fail('接线路径超过 10000 × 10000 画布范围。');
  if (dx || dy) for (const e of elements) {e.x += dx;e.y += dy;}
  return {elements,width,height,issues};
}
