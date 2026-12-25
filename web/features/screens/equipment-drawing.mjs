import {createElement, kinds, validateScene} from './model.mjs';
import {elementBounds} from './geometry.mjs';
import {editorLayers, protectedEditError} from './drawing-layers.mjs';
import {semanticEqual} from './common-selection-value.mjs';

const cardWidth = 368, gap = 24, header = 86, rowHeight = 34;
const roles = {symbol:'设备图形', title:'设备名称', subtitle:'位置与编号', slotLabel:'槽名称', slotValue:'读数', frame:'设备框'};
const symbols = new Map([
  'breaker','disconnector','transformer','threeWindingTransformer','earthingSwitch','loadSwitch','fuse',
  'currentTransformer','voltageTransformer','capacitor','reactor','surgeArrester','battery','acSource',
  'dcSource','relay','generator','motor','scInverter','scProtectionIed','scSmartTerminal','scPump','scFan',
].map(kind => [kind.toLowerCase(),kind]));
const aliases = new Map(Object.entries({
  fan:'scFan', pump:'scPump', inverter:'scInverter', protection:'scProtectionIed', sensor:'scClimateSensor',
  water:'scWaterLeak', smoke:'scSmokeDetector', manual:'scManualCallPoint', door:'scDoorContact',
  infrared:'scInfraredBeam', sf6:'scSf6Sensor', pd:'scPartialDischarge', oil:'scOilLeak',
  gasdensity:'scSf6Sensor', gasp20:'scSf6Sensor', circuitbreaker:'breaker'
}));
const names = new Map(kinds.map(k => [k.kind,k.label]));
const rowKey = ({role,slotId}) => role + '/' + (slotId || '');
const keyOf = e => rowKey(e.modelRef);
const groupedBy = (items,key) => {
  const map = new Map();
  for (const item of items) {
    const id = key(item);
    if (!map.has(id)) map.set(id,[]);
    map.get(id).push(item);
  }
  return map;
};

export function categorySymbol(category) {
  const key = category.toLowerCase().replace(/^aux\./,'').replace(/\.v\d+$/,'').replace(/[-_]/g,'');
  return symbols.get(key) || aliases.get(key) || 'rectangle';
}

// Deliberately exclude world position, style, group, layer, links, rules and wiring.
// Two 32-bit checksums are only a local merge hint. Authority comes from the directory.
function managedFields(e) {
  const role = e.modelRef.role;
  if (role === 'frame') return [e.width,e.height];
  if (role === 'symbol') return [e.kind];
  if (role !== 'slotValue') return [e.text];
  const b = e.binding;
  return [e.text, b && [b.pointId,b.nodeId,b.property,b.unit,b.decimals,
    b.states.map(s => [s.value,s.label,s.color,s.meaning])]];
}
function baseline(e) {
  const text = JSON.stringify(managedFields(e));
  let a = 2166136261, b = 5381;
  for (let i=0;i<text.length;i++) {
    a = Math.imul(a ^ text.charCodeAt(i),16777619);
    b = Math.imul(b,33) ^ text.charCodeAt(i);
  }
  const hex = x => (x >>> 0).toString(16).padStart(8,'0');
  return hex(a) + hex(b);
}
function stamp(e) {
  return {...e,modelRef:{...e.modelRef,baseline:baseline(e)}};
}
function describe(e) {
  const {role} = e.modelRef;
  if (role === 'symbol') return names.get(e.kind);
  if (role === 'slotValue') return e.binding ? e.binding.pointId + ' / ' + e.binding.nodeId + ' ' + e.binding.unit : '未绑定';
  return e.text;
}

export function equipmentLocations(directory) {
  const stations = new Map(directory.stations.map(s => [s.stationId,s.name]));
  const areas = new Map(directory.areas.map(a => [a.areaId,a]));
  return new Map(directory.equipment.map(d => {
    const path = [], seen = new Set();
    for (let area=areas.get(d.areaId); area && !seen.has(area.areaId); area=areas.get(area.parentAreaId)) {
      path.unshift(area.name);
      seen.add(area.areaId);
    }
    return [d.equipmentId,[stations.get(d.stationId),...path].join(' / ')];
  }));
}

function shortText(text,n) {
  const chars = Array.from(text);
  return chars.length > n ? chars.slice(0,n-1).join('') + '…' : text;
}

// Each slot has an independent readout. A position signal never supplies an
// inferred open/closed meaning to an electrical contact.
function card(device, location, resolved, layerId) {
  const equipmentId = device.equipmentId, kind = categorySymbol(device.category);
  const groupId = createElement('rectangle').id;
  const parts = [];
  const add = (kind,role,x,y,width,height,attrs,slotId) => {
    const modelRef = {schemaVersion:1,role,...(slotId ? {slotId} : {})};
    parts.push(stamp({...createElement(kind,x,y), width,height, groupId,equipmentId,modelRef,
      ...(layerId !== 'base' && {drawingLayerId:layerId}), ...attrs}));
  };
  add('rectangle','frame',0,0,cardWidth,header + (device.slots.length + 1)*rowHeight,
    {fill:'#f7faff',stroke:'#c7d6e8',strokeWidth:1});
  const natural = createElement(kind), scale = Math.min(44/natural.width,50/natural.height);
  const w = Math.round(natural.width*scale), h = Math.round(natural.height*scale);
  add(kind,'symbol',40-w/2,41-h/2,w,h,{stroke:'#196ab3'});
  add('text','title',74,9,278,38,{stroke:'#162d49',text:shortText(device.name,28)});
  const subtitle = [device.code,location,kind === 'rectangle' ? device.category : ''].filter(Boolean).join(' · ');
  add('text','subtitle',74,46,278,24,{stroke:'#526c86',text:shortText(subtitle,29)});
  for (const [i,slot] of device.slots.entries()) {
    const y = header + i*rowHeight;
    const {point,nodeId} = resolved?.get(slot.slotId) || {};
    const bound = point && nodeId;
    add('text','slotLabel',16,y,164,25,{stroke:'#4b637d',text:shortText(slot.name,17)},slot.slotId);
    const binding = bound && {pointId:point.pointId,nodeId,property:'value',unit:point.unit,
      decimals:point.type === 'analog' ? 2 : 0,states:[]};
    add('value','slotValue',190,y-2,162,29,{
      stroke:'#135b99',text:bound ? ('— ' + point.unit).trim() : '待绑定',
      ...(bound && {binding})
    },slot.slotId);
  }
  return parts;
}

const intersects = (a,b) => a.left < b.right+4 && a.top < b.bottom+4 && a.right+4 > b.left && a.bottom+4 > b.top;
// Sweep down each column past obstacle bottoms, including rotated artwork and cables.
function freePosition(obstacles,height,columns) {
  let best = null;
  for (let col=0;col<columns;col++) {
    const x = gap + col*(cardWidth+gap);
    let y = gap;
    for (const obstacle of obstacles) {
      if (intersects({left:x,top:y,right:x+cardWidth,bottom:y+height},obstacle))
        y = Math.ceil(obstacle.bottom) + gap;
    }
    if (y + height + gap <= 10000 && (!best || y < best.y)) best = {x,y};
  }
  return best;
}

const isModified = e => baseline(e) !== e.modelRef.baseline;
function changedPart(current,desired) {
  const next = {...current,modelRef:desired.modelRef};
  if (current.modelRef.role === 'symbol') next.kind = desired.kind;
  else next.text = desired.text;
  if (current.modelRef.role === 'slotValue') {
    if (desired.binding) next.binding = desired.binding;
    else delete next.binding;
  }
  return next;
}

function references(elements) {
  const refs = new Set();
  for (const e of elements) {
    for (const a of [e.startAnchor,e.endAnchor]) if (a) refs.add(a.elementId);
    for (const rule of e.displayRules || []) for (const c of rule.conditions) if (c.elementId) refs.add(c.elementId);
  }
  return refs;
}

function hasDependencies(e,refs) {
  return refs.has(e.id) || e.electrical || e.displayRules || e.statusBindings || e.linkScreenId ||
    e.bindingSlot || e.kind === 'wire' || (e.binding && e.modelRef.role !== 'slotValue');
}


// Build independent, opt-in patches. Only an actual directory deletion can offer
// removal. A filter, unavailable source or partial search never implies deletion.
export function planDrawing(scene,directory,selected,slots,{layers=editorLayers(scene),columns=3}={}) {
  if (directory.projectId !== scene.projectId || scene.collector) throw new Error('需要同一工程的普通画面。');
  if (!Number.isInteger(columns) || columns < 1 || columns > 8) throw new Error('每行设备数应为 1～8。');
  const existing = groupedBy(scene.elements.filter(e => e.equipmentId),e => e.equipmentId);
  const devices = new Map(directory.equipment.map(d => [d.equipmentId,d]));
  const locations = equipmentLocations(directory);
  const obstacles = scene.elements.map(e => ({...elementBounds(e),id:e.id}));
  const refs = references(scene.elements);
  const changes = [];
  const order = [...selected].sort((a,b) => {
    const present = Number(existing.has(b))-Number(existing.has(a));
    return present || (locations.get(a)||'').localeCompare(locations.get(b)||'','zh-CN',{numeric:true}) ||
      (devices.get(a)?.code || a).localeCompare(devices.get(b)?.code || b,'zh-CN',{numeric:true});
  });
  if (order.reduce((n,id) => n + (devices.has(id) ? 4+devices.get(id).slots.length*2 : 0),0) > 2000)
    throw new Error('所选模型将超过 2000 个图元，请按区域分批成图。');

  for (const equipmentId of order) {
    const device = devices.get(equipmentId), found = existing.get(equipmentId) || [];
    const managed = found.filter(e => e.modelRef);
    const change = (action,detail,patch={},target=found[0]) => changes.push({
      equipmentId,elementId:target?.id, action,detail, ...patch
    });
    const keep = (detail,target) => change('保留',detail,{blocked:true},target);
    if (found.length && !managed.length) {
      change('保留','已有手工关联图元，仅校验，不重复成图。',{blocked:true,manual:true});
      continue;
    }
    if (!layers.current || managed.some(e => layers.protectedIds.has(e.id))) {
      keep('图层隐藏、锁定或已隔离，无法修改。');
      continue;
    }
    const remove = (items,detail) => {
      if (!items.length) return;
      const guarded = items.find(e => hasDependencies(e,refs));
      if (guarded) {
        // Preserve all references, including foreign wires and rules. This
        // explicitly releases ownership without mutating the point binding.
        const replace = items.map(({modelRef,equipmentId,placementStatus,...rest}) => rest);
        change('解除关联',detail+'，存在接线或规则。仅解除设备关联，保留图元、接线和点位。',
          {confirm:true,replace},guarded);
        return;
      }
      const edited = items.some(isModified);
      change('移除',detail+'，移除 '+items.length+' 个图元'+(edited?'（含手工修改）':''),
        {confirm:true,remove:items.map(e => e.id)},items[0]);
    };
    if (!device) {
      remove(managed,'目录已无此设备');
      continue;
    }
    const parts = card(device,locations.get(equipmentId),slots.get(equipmentId),layers.current.id);
    if (!managed.length) {
      const count = parts.filter(e => e.binding).length;
      change('新增',(parts[1].kind === 'rectangle' ? device.category+'（通用图形）' : names.get(parts[1].kind))+' · '+count+' / '+device.slots.length+' 槽已匹配',
        {add:parts,columns,confirm:false});
      continue;
    }
    const byKey = new Map(managed.map(e => [keyOf(e),e]));
    if (byKey.size !== managed.length) {
      keep('同一模型成员存在多个副本，无法确定更新对象。');
      continue;
    }
    const desiredKeys = new Set(parts.map(keyOf));
    for (const [slotId,items] of groupedBy(managed.filter(e => e.modelRef.slotId && !desiredKeys.has(keyOf(e))), e => e.modelRef.slotId)) {
      remove(items,'设备已移除槽 '+slotId);
    }
    const missing = [];
    for (const part of parts.slice(1)) {
      const current = byKey.get(keyOf(part));
      if (!current) {missing.push(part);continue;}
      if (semanticEqual(managedFields(current),managedFields(part))) continue;
      const {role,slotId} = current.modelRef;
      const label = roles[role] + (slotId ? ' · ' + device.slots.find(s => s.slotId === slotId).name : '');
      const detail = label + '　' + describe(current) + ' → ' + describe(part);
      if (role === 'symbol' && (isModified(current) || hasDependencies(current,refs))) {
        keep(detail+'，请用兼容换型复核端子。',current);
        continue;
      }
      const manual = isModified(current);
      const unbind = role === 'slotValue' && current.binding && !part.binding;
      const review = role === 'slotValue' && (hasDependencies(current,refs) || !!unbind);
      change(manual ? '冲突' : review ? '复核' : '更新',detail,
        {confirm:manual || review,replace:[changedPart(current,part)]},current);
    }
    const frame = byKey.get('frame/');
    if (!frame) {keep('设备框缺失，无法自动补齐布局。');continue;}
    if (!missing.length) continue;
    if (frame.rotation || isModified(frame) || managed.some(e => e.rotation || e.groupId !== frame.groupId)) {
      keep('设备框尺寸、旋转或分组已变，请先整理布局再补齐成员。',frame);
      continue;
    }
    const add = [];
    let bottom = header;
    const slotsY = new Map();
    for (const e of managed) if (e.modelRef.slotId) {
      const y = e.y - frame.y + (e.modelRef.role === 'slotValue' ? 2 : 0);
      slotsY.set(e.modelRef.slotId,y);
      bottom = Math.max(bottom, y + rowHeight);
    }
    for (const e of missing) {
      const {slotId,role} = e.modelRef;
      if (slotId && !slotsY.has(slotId)) {slotsY.set(slotId,bottom);bottom += rowHeight;}
      const y = slotId ? slotsY.get(slotId) - (role === 'slotValue' ? 2 : 0) : e.y;
      const next = {...e,x:e.x+frame.x,y:y+frame.y,layer:frame.layer,groupId:frame.groupId};
      if (frame.drawingLayerId) next.drawingLayerId = frame.drawingLayerId;
      else delete next.drawingLayerId;
      if (!frame.groupId) delete next.groupId;
      add.push(next);
    }
    const height = Math.max(frame.height, bottom + 6);
    const extension = {...elementBounds(frame),top:frame.y+frame.height,bottom:frame.y+height};
    const occupied = obstacles.filter(o => o.id !== frame.id);
    const boxes = add.map(elementBounds);
    if (occupied.some(o => (height > frame.height && intersects(extension,o)) ||
        boxes.some(box => intersects(box,o)))) {
      keep('新增槽位会遮挡原图，请移开相邻图元后再补齐。',frame);
      continue;
    }
    const replace = height > frame.height ? [stamp({...frame,height})] : [];
    if (replace.length) obstacles.push(extension);
    change('补齐','添加 '+missing.length+' 个成员 · '+[...new Set(missing.map(e => e.modelRef.slotId || roles[e.modelRef.role]))].join('、'),
      {add,replace},frame);
  }
  return changes;
}

export function previewDrawing(scene,changes,layers=editorLayers(scene)) {
  const remove = new Set(), replace = new Map(), add = [], cards = [];
  for (const change of changes) {
    if (change.blocked) continue;
    for (const id of change.remove || []) remove.add(id);
    for (const e of change.replace || []) replace.set(e.id,e);
    if (change.columns) cards.push(change);
    else add.push(...(change.add || []));
  }
  const retained = scene.elements.filter(e => !remove.has(e.id)).map(e => replace.get(e.id) || e);
  // Pack after selection. A removed card can free room for a new
  // device, and deselecting an addition must not leave an empty column.
  const obstacles = [...retained,...add].map(elementBounds);
  for (const card of cards) {
    const [frame] = card.add;
    obstacles.sort((a,b) => a.top-b.top);
    const pos = freePosition(obstacles,frame.height,card.columns);
    if (!pos) throw new Error('画布空间不足，请增加列数或减少设备。');
    const parts = card.add.map(e => ({...e,x:e.x+pos.x-frame.x,y:e.y+pos.y-frame.y}));
    obstacles.push(elementBounds(parts[0]));
    add.push(...parts);
  }
  const next = {...scene,elements:[...retained,...add]};
  for (const e of [...add,...[...replace.values()].filter(e => e.modelRef?.role === 'frame')]) {
    const bounds = elementBounds(e);
    next.width = Math.max(next.width,Math.ceil(bounds.right)+gap);
    next.height = Math.max(next.height,Math.ceil(bounds.bottom)+gap);
  }
  if (next.width > 10000 || next.height > 10000) throw new Error('成图超出画布上限，请调整列数或按区域拆图。');
  const error = protectedEditError(scene,next,layers) || validateScene(next)[0];
  if (error) throw new Error(error);
  if (new TextEncoder().encode(JSON.stringify(next)).length > 2*1024*1024) throw new Error('画面超过 2 MiB，请按区域拆图。');
  return next;
}

// Explicit association for imported or hand-drawn artwork. It neither grants
// point access nor turns user geometry into a generated card.
export function linkDrawing(scene,ids,device,layers=editorLayers(scene)) {
  if (scene.collector) throw new Error('集电图请使用装置清单。');
  const chosen = new Set(ids);
  const members = scene.elements.filter(e => chosen.has(e.id));
  if (!chosen.size || members.length !== chosen.size) throw new Error('选区已变化，请重新选择。');
  const generated = new Set(members.filter(e => e.modelRef).map(e => e.equipmentId));
  if (generated.size && device) throw new Error('自动成图的设备请先解除关联。');
  const points = new Set(device?.pointBindings.map(b => b.pointId));
  const elements = scene.elements.map(e => {
    if (!chosen.has(e.id) && !(e.modelRef && generated.has(e.equipmentId))) return e;
    if (e.panel || scene.navigation && e.groupId === scene.navigation.groupId) throw new Error('面板和导航不能关联设备。');
    if (device && [e.binding,...Object.values(e.statusBindings || {})].some(b => b && !points.has(b.pointId)))
      throw new Error('所选图元已有绑定点未被该设备的槽引用，请先核对。');
    const {modelRef,equipmentId,placementStatus,...rest} = e;
    return device ? {...rest,equipmentId:device.equipmentId,placementStatus:'manual'} : rest;
  });
  const next = {...scene,elements};
  const error = protectedEditError(scene,next,layers) || validateScene(next)[0];
  if (error) throw new Error(error);
  return next;
}
