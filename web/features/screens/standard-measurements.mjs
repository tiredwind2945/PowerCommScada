import {createElement,validateScene} from './model.mjs';
import {elementBounds} from './geometry.mjs';
import {editorLayers,placeOnCurrentLayer,protectedEditError} from './drawing-layers.mjs';
import {semanticEqual} from './common-selection-value.mjs';
import {standardMeasurementRole} from './standard-markers.mjs';

const fail=message=>{throw Error(message);};
const cx=e=>e.x+e.width/2;
const cy=e=>e.y+e.height/2;
const labels={position:'开关位置',current:'电流',power:'有功功率',reactive:'无功功率',voltage:'电压'};
const symbols={current:'I',power:'P',reactive:'Q',voltage:'U'};
const order=Object.keys(symbols);
const rowWidth=166,rowHeight=24,pitch=30;
const key=(id,role)=>id+'/'+role;

// Tie the display to an identified interval, including its two model nodes.
// An unrelated breaker on the same drawing is never a placement candidate.
function intervals(plan) {
  const list=new Map();
  const add=(id,kind,from,to,location,tailId)=>list.set(id,{kind,from,to,location,tailId});
  for (const s of plan.sections) {
    if (s.incoming) add(s.incoming.equipmentId,'breaker',s.incoming.sourceId,s.incoming.hvId || s.nodeId,'incoming');
    for (const f of s.feeders) {
      add(f.isolatorId,'disconnector',s.nodeId,f.middleId,'isolator');
      if (f.selectorBId) add(f.selectorBId,'disconnector',plan.sections[1].nodeId,f.middleId,'isolator');
      if (f.lineIsolatorId) add(f.lineIsolatorId,'disconnector',f.endId,f.tailId,'isolator');
      add(f.breakerId,'breaker',f.middleId,f.endId,'outgoing',f.tailId);
    }
  }
  if (plan.tieId) {
    const side=s=>plan.templateId==='innerBridge'?s.incoming.hvId:
      plan.templateId==='outerBridge'?s.incoming.sourceId:s.nodeId;
    add(plan.tieId,'breaker',side(plan.sections[0]),side(plan.sections[1]),
      plan.templateId==='double'?'coupler':'tie');
  }
  return list;
}

function primaryElements(elements) {
  const devices=new Map(),nodes=new Map(),leads=new Map();
  for (const e of elements) {
    if (e.primaryRef?.role==='device') devices.set(e.equipmentId,e);
    if (e.primaryRef?.role==='node') nodes.set(e.primaryRef.nodeId,e);
    if (e.primaryRef?.role==='lead') {
      if (!leads.has(e.equipmentId)) leads.set(e.equipmentId,new Set());
      leads.get(e.equipmentId).add(e.primaryRef.nodeId);
    }
  }
  return {devices,nodes,leads};
}

function slotsFor({location},host,count) {
  const x=cx(host),y=cy(host);
  // Incoming values fit between the upper margin and bus caption. For a
  // very narrow drawing, also try the far side of the incoming label.
  if (location==='coupler') return [{x:x+168,y:y-58}];
  if (location==='incoming') {
    const top=Math.max(8,y-68);
    const offsets=Array.from({length:5-count},(_,i)=>i*pitch);
    return [Math.max(6,x-200),x+152].flatMap(left=>[...offsets,-pitch,12,-12].map(d=>({x:left,y:top+d})));
  }
  // Reserve the first 76 units below the tie for its caption and state.
  const top=location==='tie'?y+76:y+26;
  return Array.from({length:12-count+1},(_,i)=>({x:x-26,y:top+i*pitch}));
}

function chooseBlock(interval,host,count,obstacles,id) {
  const height=rowHeight+(count-1)*pitch;
  for (const {x,y} of slotsFor(interval,host,count)) {
    if (x<0 || y<0 || x+rowWidth+24>10000 || y+height+24>10000) continue;
    if (obstacles.some(b=>x-4<=b.right && x+rowWidth+4>=b.left && y-4<=b.bottom && y+height+4>=b.top)) continue;
    obstacles.push({left:x,right:x+rowWidth,top:y,bottom:y+height});
    return {x,y};
  }
  fail(id+' 附近没有足够的连续量测位置，请腾出空间、减少量测或拆图。');
}

function slot({binding,role,slotId}) {
  const {property,unit,decimals}=binding;
  return {key:slotId,label:labels[role],property,unit,decimals};
}

function pair(assignment,x,y) {
  const {equipmentId,role,binding}=assignment;
  const value=createElement('value',x+26,y);
  const common={equipmentId,groupId:'std-'+role+'-'+value.id,height:rowHeight,layer:3};
  return [
    {...createElement('text',x,y),...common,width:22,stroke:'#4b637d',text:symbols[role]},
    {...value,...common,width:rowWidth-26,stroke:'#125b80',text:'— '+binding.unit,
      bindingSlot:slot(assignment),binding}
  ];
}

// Assignments are already resolved and explicitly accepted by the operator.
// This pass creates only screen graphics, never a catalogue or source role.
export function placeStandardMeasurements(scene,plan,assignments,{layers=editorLayers(scene)}={}) {
  if (scene.collector) fail('请选择普通接线图。');
  const invalid=validateScene(scene)[0];
  if (invalid) fail(invalid);
  const changes=[],issues=[];
  if (!assignments.length) return {scene,changes,issues};
  const bays=intervals(plan),{devices,nodes,leads}=primaryElements(scene.elements);
  const elements=new Map(scene.elements.map(e=>[e.id,e])),pending=new Map();
  const existing=new Map(),used=new Set(),slots=new Set();
  for (const e of scene.elements) {
    const role=standardMeasurementRole(e);
    if (role) {
      const k=key(e.equipmentId,role);
      existing.set(k,existing.has(k)?null:e);
    }
    if (e.equipmentId && e.bindingSlot) slots.add(key(e.equipmentId,e.bindingSlot.key));
  }
  function changed(assignment,e) {
    const {role,equipmentId,binding:{pointId,nodeId}}=assignment;
    changes.push({action:role==='position'?'绑定位置':'布置量测',elementId:e.id,
      detail:equipmentId+' · '+labels[role]+' · '+pointId+' / '+nodeId});
  }
  for (const a of assignments) {
    const {equipmentId:id,role,binding,slotId}=a;
    const bay=bays.get(id),device=devices.get(id),endpoints=leads.get(id);
    if (!bay || device?.kind!==bay.kind || !endpoints?.has(bay.from) || !endpoints.has(bay.to))
      fail(id+' 未按方案完整接线，请先核对间隔。');
    const position=role==='position';
    if (!Object.hasOwn(labels,role) || !position && device.kind!=='breaker' ||
        binding?.property!==(position?'state':'value')) fail(id+' 的测点角色与图元不匹配。');
    if (position && !['open','closed'].every(meaning=>binding.states?.some(s=>s.meaning===meaning)))
      fail(id+' 的位置点缺少明确分合语义。');
    const k=key(id,role),slotKey=key(id,slotId);
    if (used.has(k)) fail(id+' 重复选择'+labels[role]+'。');
    used.add(k);
    const previous=existing.get(k);
    if (previous && previous.bindingSlot.key===slotId && semanticEqual(previous.binding,binding)) continue;
    if (existing.has(k) || slots.has(slotKey) || position && (device.binding || device.bindingSlot))
      fail(id+' 的'+labels[role]+'或设备槽已使用，请先核对原图。');
    if (layers.protectedIds.has(device.id)) fail(id+' 位于受保护的图层，请先显示并解锁。');
    slots.add(slotKey);
    if (position) {
      elements.set(device.id,{...device,bindingSlot:slot(a),binding});
      changed(a,device);
    } else {
      if (!pending.has(id)) pending.set(id,[]);
      pending.get(id).push(a);
    }
  }
  if (pending.size) {
    const obstacles=scene.elements.map(elementBounds);
    for (const [id,bay] of bays) {
      const rows=pending.get(id);
      if (!rows) continue;
      const host=bay.location==='outgoing'?nodes.get(bay.tailId || bay.to):devices.get(id);
      if (!host) fail(id+' 缺少出线端，请先按方案补齐间隔。');
      const {x,y}=chooseBlock(bay,host,rows.length,obstacles,id);
      rows.sort((a,b)=>order.indexOf(a.role)-order.indexOf(b.role)).forEach((row,i)=>{
        const [label,value]=pair(row,x,y+pitch*i);
        elements.set(label.id,label);
        elements.set(value.id,value);
        changed(row,value);
      });
    }
  }
  if (!changes.length) return {scene,changes,issues};
  let next={...scene,elements:[...elements.values()]};
  if (pending.size) {
    next=placeOnCurrentLayer(scene,next,layers);
    for (const e of next.elements.slice(scene.elements.length)) {
      next.width=Math.max(next.width,Math.ceil(e.x+e.width)+24);
      next.height=Math.max(next.height,Math.ceil(e.y+e.height)+24);
    }
  }
  const error=protectedEditError(scene,next,layers) || validateScene(next)[0];
  if (error) fail(error+' 请核对量测数量、点位和图幅。');
  return {scene:next,changes,issues};
}

// Reflow is explicit. Translate complete reading groups by the displacement
// of their own line end (or incoming/tie device). Never match by column,
// regenerate a binding, or reset a hand-edited label/offset.
export function followStandardMeasurements(before,after,plan) {
  const groups=new Map(),values=[];
  for (const e of before.values()) {
    if (!e.groupId) continue;
    if (!groups.has(e.groupId)) groups.set(e.groupId,[]);
    groups.get(e.groupId).push(e);
    if (e.kind==='value' && standardMeasurementRole(e)) values.push(e);
  }
  if (!values.length) return;
  const bays=intervals(plan),{devices,nodes}=primaryElements(before.values());
  const target=primaryElements(after.values()).nodes;
  for (const value of values) {
    const id=value.equipmentId,bay=bays.get(id);
    if (!bay) continue;
    const end=bay.location==='outgoing' && (nodes.get(bay.tailId) || nodes.get(bay.to));
    const old=end || devices.get(id);
    if (!old) continue;
    const current=target.get(bay.tailId) || after.get(old.id);
    let dx=cx(current)-cx(old),dy=cy(current)-cy(old);
    // Aligning an individually dragged line end must not shift a reading
    // that is already in the destination column or on its expected row.
    if (end && current.id===end.id) {
      if (Math.abs(value.x-cx(current))<1e-6) dx=0;
      const row=(value.y-cy(current)-26)/pitch;
      if (row>=0 && row<12 && Math.abs(row-Math.round(row))<1e-6) dy=0;
    }
    if (Math.abs(dx)<1e-6 && Math.abs(dy)<1e-6) continue;
    const members=groups.get(value.groupId);
    const label=members.find(e=>e.kind==='text' && !e.primaryRef && !e.modelRef && !e.componentRef);
    if (members.length!==2 || label?.equipmentId!==id)
      fail(id+' 的量测分组已变更，请核对原图后重排。');
    for (const e of members) after.set(e.id,{...e,x:e.x+dx,y:e.y+dy});
  }
}
