import {validateScene} from './model.mjs';
import {primaryKey} from './primary-references.mjs';
import {emptyWiring,primaryKinds,primaryWiringErrors,stationWiring} from '../equipment/primary-wiring.mjs';
import {elementBounds} from './geometry.mjs';
import {editorLayers,placeOnCurrentLayer,protectedEditError} from './drawing-layers.mjs';
import {semanticEqual} from './common-selection-value.mjs';
import {ensureSamePorts,voltageLabel} from './electrical-model.mjs';
import {layoutPrimary,primaryLead} from './primary-layout.mjs';

const role = e => e.primaryRef?.role;
const isLead = e => role(e) === 'lead';
const owned = e => !!e.primaryRef;
const memberKey = e => role(e).startsWith('device') ? 'd/'+e.equipmentId : 'n/'+e.primaryRef.nodeId;
const index = elements => new Map(elements.filter(owned).map(e => [primaryKey(e),e]));
const anchored = (e,id) => e.startAnchor?.elementId === id || e.endAnchor?.elementId === id;

function blocks(elements) {
  const result = [];
  for (const e of elements) {
    if (e.kind !== 'wire') result.push(elementBounds(e));
    else for (const [i,p] of e.points.slice(1).entries()) {
      const q = e.points[i];
      result.push({left:e.x+Math.min(p.x,q.x),top:e.y+Math.min(p.y,q.y),
        right:e.x+Math.max(p.x,q.x),bottom:e.y+Math.max(p.y,q.y)});
    }
  }
  return result;
}

const shift = (e,dx,dy) => ({...e,x:e.x+dx,y:e.y+dy});
// Keep incoming groups together. Prefer the ideal model position, then a
// free interval on a nearby row. Never push existing equipment out of the way.
function vacancy(items,obstacles) {
  const boxes = items.map(elementBounds);
  const left = Math.min(...boxes.map(b => b.left)), top = Math.min(...boxes.map(b => b.top));
  const width = Math.max(...boxes.map(b => b.right))-left;
  const height = Math.max(...boxes.map(b => b.bottom))-top;
  const at = (x,y) => x>=16 && y>=16 && x+width<=9976 && y+height<=9976 &&
    !obstacles.some(b => b.left<x+width+12 && b.right>x-12 && b.top<y+height+12 && b.bottom>y-12);
  if (at(left,top)) return items;
  const rows = [top,24,...new Set(obstacles.map(b => Math.ceil(b.bottom)+24))];
  rows.sort((a,b) => Math.abs(a-top)-Math.abs(b-top));
  for (const y of rows.slice(0,600)) {
    if (at(left,y)) return items.map(e => shift(e,0,y-top));
    let x = 24;
    for (const b of obstacles) {
      if (b.top>=y+height+12 || b.bottom<=y-12 || b.right<=x-12) continue;
      if (b.left>=x+width+12) break;
      x = Math.ceil(b.right)+24;
    }
    if (at(x,y)) return items.map(e => shift(e,x-left,y-top));
  }
  throw new Error('没有足够空间放置新设备和节点，请整理画布后重试。');
}

export function placePrimaryDiagram(incoming,existing) {
  if (!existing.length) return incoming;
  return vacancy(incoming,blocks(existing).sort((a,b) => a.left-b.left));
}

function collectGroups(elements) {
  const groups = new Map();
  for (const e of elements) {
    const key = memberKey(e);
    if (!groups.has(key)) groups.set(key,[]);
    groups.get(key).push(e);
  }
  return groups;
}

function dependencies(scene) {
  const referenced = new Set();
  for (const e of scene.elements) {
    if (!isLead(e)) {
      if (e.startAnchor) referenced.add(e.startAnchor.elementId);
      if (e.endAnchor) referenced.add(e.endAnchor.elementId);
    }
    for (const rule of e.displayRules || []) for (const c of rule.conditions)
      if (c.elementId) referenced.add(c.elementId);
    if (e.binding || e.statusBindings || e.linkScreenId || e.displayRules ||
        e.electrical && e.electrical.role !== 'node' || e.bindingSlot ||
        e.primaryRef?.baseText && e.primaryRef.baseText !== e.text) referenced.add(e.id);
  }
  return referenced;
}

function mergeMember(old,ideal,title,note,issues,scene) {
  if (role(old).endsWith('Label')) {
    if (old.text !== old.primaryRef.baseText && old.text !== ideal.text) {
      issues.push(title+' 的手工标签“'+old.text+'”已保留。');
      return old;
    }
    if (ideal.text === old.text && ideal.text === old.primaryRef.baseText) return old;
    note('改名',old,old.text+' → '+ideal.text);
    return {...old,text:ideal.text,primaryRef:ideal.primaryRef};
  }
  let next = old;
  if (old.kind !== ideal.kind) {
    if (scene.elements.some(e => !isLead(e) && anchored(e,old.id)) || old.electrical?.role === 'port')
      throw new Error(title+' 有手工接线或跨图端口，请先核对外部关联再换型。');
    if (role(old) === 'node') {
      next = {...old,kind:ideal.kind,width:ideal.width,height:ideal.height,
        x:old.x+(old.width-ideal.width)/2,y:old.y+(old.height-ideal.height)/2,
        electrical:{...old.electrical,terminal:ideal.electrical.terminal}};
    } else next = {...old,kind:ideal.kind};
    note('换型',old,title+' → '+(primaryKinds[ideal.kind] || (ideal.kind === 'busbar'?'母线':'连接点')),true);
  }
  if (role(old) === 'node' && next.electrical.voltageV !== ideal.electrical.voltageV) {
    if (old.electrical.role === 'port') throw new Error(title+' 的跨图端口电压需在两张图同步处理。');
    note('电压',old,title+' · '+voltageLabel(next.electrical.voltageV)+' → '+voltageLabel(ideal.electrical.voltageV),true);
    next = {...next,electrical:{...next.electrical,voltageV:ideal.electrical.voltageV}};
  }
  return next;
}

function addGroups(additions,current,obstacles) {
  const placed = [];
  const siblings = collectGroups(current.filter(e => owned(e) && !isLead(e)));
  const bounds = blocks(obstacles);
  if (bounds.length>30000) throw new Error('原图线段过多，请拆分画面后添加一次设备。');
  for (const [key,group] of collectGroups(additions)) {
    const sibling = siblings.get(key)?.[0];
    const parts = vacancy(group,bounds.sort((a,b) => a.left-b.left));
    for (const part of parts) {
      if (sibling?.groupId) part.groupId = sibling.groupId;
      bounds.push(elementBounds(part));
      placed.push(part);
    }
  }
  return placed;
}

// Removed nodes may have no station field left in the directory. Use only
// explicit old leads as evidence. Never infer ownership from screen positions.
function stationMembership(elements,equipment,nodes) {
  const members = new Map(), neighbors = new Map();
  function register(key,station) {
    if (!neighbors.has(key)) neighbors.set(key,new Set());
    if (station) members.set(key,station);
  }
  for (const e of elements.filter(owned)) {
    const device = 'd/'+e.equipmentId, node = 'n/'+e.primaryRef.nodeId;
    if (e.equipmentId) register(device,equipment.get(e.equipmentId)?.stationId);
    if (e.primaryRef.nodeId) register(node,nodes.get(e.primaryRef.nodeId)?.stationId);
    if (isLead(e)) {
      neighbors.get(device).add(node);
      neighbors.get(node).add(device);
    }
  }
  const seen = new Set();
  for (const key of neighbors.keys()) {
    if (seen.has(key)) continue;
    const group = new Set([key]), owners = new Set();
    for (const id of group) {
      seen.add(id);
      if (members.has(id)) owners.add(members.get(id));
      for (const neighbor of neighbors.get(id)) group.add(neighbor);
    }
    if (owners.size === 1) for (const id of group) members.set(id,[...owners][0]);
  }
  return members;
}

export function planPrimaryUpdate(scene,directory,stationId,layers=editorLayers(scene),includeOrphans=false,subset=null) {
  if (scene.projectId !== directory.projectId || scene.collector) throw new Error('请选择同一工程的普通画面。');
  if (!directory.stations.some(s => s.stationId === stationId)) throw new Error('请选择当前工程的站点。');
  const invalid = primaryWiringErrors(directory)[0] || validateScene(scene)[0];
  if (invalid) throw new Error(invalid);
  const wiring = directory.primaryWiring || emptyWiring();
  // A reverse-modelled drawing may intentionally show only part of a station.
  // Only project the layout. Validate and resolve ownership against the full directory.
  const projected = subset ? {...directory,primaryWiring:subset.wiring} : directory;
  const station = stationWiring(projected,stationId);
  const layout = station.devices.length || station.nodes.length ? layoutPrimary(projected,stationId) :
    {elements:[],width:0,height:0,issues:[]};
  const issues = [...layout.issues], changes = [];
  const note = (action,e,detail,confirm=false) => changes.push({action,elementId:e.id,detail,confirm});
  const eq = new Map(directory.equipment.map(d => [d.equipmentId,d]));
  const nodes = new Map(wiring.nodes.map(n => [n.nodeId,n]));
  const devices = new Map(wiring.devices.map(d => [d.equipmentId,d]));
  const membership = stationMembership(scene.elements,eq,nodes);
  const stationOf = e => e.equipmentId ? eq.get(e.equipmentId)?.stationId || membership.get('d/'+e.equipmentId) :
    nodes.get(e.primaryRef.nodeId)?.stationId || membership.get('n/'+e.primaryRef.nodeId);
  const unresolved = !subset && directory.stations.length > 1 ? scene.elements.filter(e => owned(e) && !stationOf(e)).length : 0;
  const scope = e => owned(e) && (subset ?
    (e.equipmentId ? subset.devices.has(e.equipmentId) : subset.nodes.has(e.primaryRef.nodeId)) :
    (stationOf(e) ? stationOf(e) === stationId : !unresolved || includeOrphans));
  if (unresolved) issues.push(unresolved+' 个模型图元已失去站点归属。'+
    (includeOrphans ? '本次将一并处理，请核对移除项。' : '本次暂时保留，保存前需复核。'));
  const inventory = index(scene.elements), target = index(layout.elements);
  const retired = scene.elements.filter(e => scope(e) && !target.has(primaryKey(e)));
  const referenced = dependencies(scene), preserve = new Set();
  const oldNames = new Map(scene.elements.filter(e => role(e) === 'nodeLabel').map(e => [e.primaryRef.nodeId,e.text]));
  const nodeName = id => nodes.get(id)?.name || oldNames.get(id) || id;
  const title = e => eq.get(e.equipmentId)?.name || e.equipmentId || nodeName(e.primaryRef.nodeId);
  const replacements = new Map(), remove = new Set();
  for (const e of retired) if (referenced.has(e.id)) {
    if (isLead(e)) throw new Error(title(e)+' 的待移除引线有关联绑定或显示规则，请先解除引用。');
    preserve.add(memberKey(e));
  }
  for (const e of retired) {
    if (!isLead(e) && preserve.has(memberKey(e))) {
      const {equipmentId,primaryRef,placementStatus,...manual} = e;
      replacements.set(e.id,manual);
      note('转手工',e,title(e)+' 已离开模型，保留手工关联、绑定和图形。',true);
    } else {
      remove.add(e.id);
      note(isLead(e) ? '断开' : '移除',e,isLead(e) ? title(e)+' · T'+e.startAnchor.terminal+
        ' → '+nodeName(e.primaryRef.nodeId) : e.text || title(e),true);
    }
  }
  const newItems = [], retyped = new Set();
  for (const e of layout.elements.filter(e => !isLead(e))) {
    const current = inventory.get(primaryKey(e));
    if (!current) {
      if (subset && role(e).endsWith('Label') && subset.existing.has(memberKey(e))) continue;
      newItems.push(e);
      if (!role(e).endsWith('Label')) note('新增',e,title(e)+' · '+(primaryKinds[e.kind] || voltageLabel(e.electrical.voltageV)));
      else if (inventory.has(JSON.stringify([role(e).startsWith('device') ? 'device':'node',e.equipmentId || e.primaryRef.nodeId,''])))
        note('补标签',e,e.text);
      continue;
    }
    const next = mergeMember(current,e,title(e),note,issues,scene);
    if (current.kind !== next.kind) retyped.add(current.id);
    if (next !== current) replacements.set(current.id,next);
  }

  const retained = scene.elements.filter(e => !remove.has(e.id)).map(e => replacements.get(e.id) || e);
  const obstacles = retained.filter(e => !isLead(e) || target.get(primaryKey(e))?.primaryRef.nodeId === e.primaryRef.nodeId);
  let added;
  const fresh = !scene.elements.some(scope);
  if (fresh && layout.elements.length) {
    // The initial diagram is one unit. Preserve every elbow and bus tap when
    // translating it into a scene that already contains manual artwork.
    added = placePrimaryDiagram(layout.elements,obstacles);
    for (const e of added.filter(isLead)) note('接入',e,title(e)+' · T'+e.startAnchor.terminal+' → '+nodeName(e.primaryRef.nodeId));
  } else {
    added = addGroups(newItems,retained,obstacles);
    const members = [...retained,...added];
    const sources = new Map(members.filter(e => role(e) === 'device').map(e => [e.equipmentId,e]));
    const ends = new Map(members.filter(e => role(e) === 'node').map(e => [e.primaryRef.nodeId,e]));
    for (const ideal of layout.elements.filter(isLead)) {
      const old = inventory.get(primaryKey(ideal));
      const device = sources.get(ideal.equipmentId), node = ends.get(ideal.primaryRef.nodeId);
      const terminal = devices.get(ideal.equipmentId).terminals.find(t => t.terminalId === ideal.primaryRef.terminalId);
      if (old && old.startAnchor.elementId === device.id && old.startAnchor.terminal === terminal.number &&
          old.endAnchor.elementId === node.id && !retyped.has(device.id) && !retyped.has(node.id)) continue;
      const wire = primaryLead(device,terminal,node,members,old);
      const from = old && 'T'+old.startAnchor.terminal+' '+nodeName(old.primaryRef.nodeId)+' → ';
      note(old?'改接':'接入',wire,title(ideal)+' · '+(from || '')+'T'+terminal.number+' '+nodeName(terminal.nodeId),!!old);
      if (old) replacements.set(old.id,wire);
      else added.push(wire);
    }
  }
  const original = retained.map(e => replacements.get(e.id) || e);
  let next = {...scene,elements:[...original,...added]};
  if (added.length) next = placeOnCurrentLayer(scene,next,layers);
  for (const e of [...added,...replacements.values()]) {
    const box = elementBounds(e);
    next.width = Math.max(next.width,Math.ceil(box.right)+24);
    next.height = Math.max(next.height,Math.ceil(box.bottom)+24);
  }
  if (fresh && !retained.length) {
    next.width = Math.max(next.width,layout.width);
    next.height = Math.max(next.height,layout.height);
  }
  if (next.width>10000 || next.height>10000) throw new Error('单线图超出画布，请调整布局或缩小范围。');
  ensureSamePorts(scene,next);
  const blocked = protectedEditError(scene,next,layers) || validateScene(next)[0];
  if (blocked) throw new Error(blocked);
  if (new TextEncoder().encode(JSON.stringify(next)).length>2*1024*1024)
    throw new Error('单线图超过 2 MiB，请拆分画面。');
  const leads = next.elements.filter(e => scope(e) && isLead(e));
  const terminalCount = station.devices.reduce((n,d) => n+d.terminals.length,0);
  const expected = station.devices.flatMap(d => d.terminals.filter(t => t.nodeId));
  if (leads.length !== expected.length || leads.some(e => {
    const t = devices.get(e.equipmentId)?.terminals.find(t => t.terminalId === e.primaryRef.terminalId);
    return !t || t.number !== e.startAnchor.terminal || t.nodeId !== e.primaryRef.nodeId;
  })) throw new Error('引线与模型端子不一致，未应用更新。');
  return {scene:next,changes,issues,unresolved,requiresReview:changes.some(c => c.confirm),
    unchanged:leads.filter(e => semanticEqual(inventory.get(primaryKey(e)),e)).length,
    connected:leads.length,terminalCount,deviceCount:station.devices.length,nodeCount:station.nodes.length};
}
