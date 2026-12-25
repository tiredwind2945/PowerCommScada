import {validateScene} from './model.mjs';
import {elementBounds} from './geometry.mjs';
import {primaryKey,primaryIssues} from './primary-references.mjs';
import {editorLayers,placeOnCurrentLayer,protectedEditError} from './drawing-layers.mjs';
import {ensureSamePorts} from './electrical-model.mjs';
import {semanticEqual} from './common-selection-value.mjs';
import {anchorPosition,remapWireAnchors,sameWireAnchor} from './wire-anchors.mjs';
import {placePrimaryDiagram} from './primary-update.mjs';
import {primaryLead} from './primary-layout.mjs';
import {layoutStandard,standardPitch,standardTapInset} from './standard-layout.mjs';
import {followStandardMeasurements} from './standard-measurements.mjs';
import {standardMeasurementRole} from './standard-markers.mjs';
import {parallelBusCrossings} from './scheme-crossings.mjs';

const fail=message=>{throw Error(message);};
const role=e=>e.primaryRef?.role;
const cx=e=>e.x+e.width/2;
const cy=e=>e.y+e.height/2;
const shift=(e,dx,dy)=>({...e,x:e.x+dx,y:e.y+dy});
const near=(a,b)=>Math.abs(a-b)<1e-5;
const same=(a,b)=>near(a.x,b.x)&&near(a.y,b.y);
const ends=['startAnchor','endAnchor'];
const index=elements=>new Map(elements.map(e=>[e.id,e]));
const byOwner=e=>e.equipmentId?'device/'+e.equipmentId:'node/'+e.primaryRef.nodeId;
const label=e=>role(e)?.endsWith('Label');
const needsReflow=message=>fail(message+'。请核对原图，或选择重排方案内图元。');

// The layout is disposable. Retain the original drawing's identities before
// calculating changes, including IDs referenced by manual wires and rules.
function identify(elements,scene) {
  const current=new Map(scene.elements.filter(e=>e.primaryRef).map(e=>[primaryKey(e),e]));
  const ids=new Map(),groups=new Map();
  for (const e of elements) {
    const prior=current.get(primaryKey(e));
    ids.set(e.id,prior?.id || e.id);
    if (e.groupId && prior?.groupId) groups.set(e.groupId,prior.groupId);
  }
  return elements.map(e=>({
    ...remapWireAnchors(e,ids),id:ids.get(e.id),...(e.groupId && {groupId:groups.get(e.groupId)||e.groupId})
  }));
}

function boxes(e) {
  if (e.kind!=='wire' || e.rotation%360) return [elementBounds(e)];
  return e.points.slice(1).map((p,i)=>{
    const q=e.points[i];
    return {left:e.x+Math.min(p.x,q.x),top:e.y+Math.min(p.y,q.y),
      right:e.x+Math.max(p.x,q.x),bottom:e.y+Math.max(p.y,q.y)};
  });
}

const touches=(a,b)=>a.left<=b.right && a.right>=b.left && a.top<=b.bottom && a.bottom>=b.top;
const toBus=(e,bus)=>role(e)==='lead' && e.endAnchor.elementId===bus.id;

// A selected interval is moved as a whole. Align to an existing tap first;
// never derive the location of a new bay from the label or its screen order.
function alignIntervals(scene,targets,plan,selected,issues) {
  const before=index(scene.elements),result=new Map();
  const byNode=new Map(),byDevice=new Map(),leads=new Map();
  for (const e of targets) {
    if (role(e)==='node') byNode.set(e.primaryRef.nodeId,e);
    if (role(e)==='device') byDevice.set(e.equipmentId,e);
    if (role(e)==='lead') {
      if (!leads.has(e.equipmentId)) leads.set(e.equipmentId,[]);
      leads.get(e.equipmentId).push(e);
    }
  }
  const offsets=new Map();
  const structures=targets.filter(e=>!label(e) && role(e)!=='lead');
  const hosts=new Map(structures.map(e=>[byOwner(e),e]));
  const complete=targets.every(e=>before.has(e.id));
  const buses=plan.sections.map(s=>before.get(byNode.get(s.nodeId).id));
  if (!selected) {
    const fixed=complete && !plan.sections.some(s=>s.spares);
    if (buses.length===2 && buses.every(Boolean) &&
      (!near(cy(buses[0]),cy(buses[1])) || buses[0].x+buses[0].width>=buses[1].x)) {
      if (!fixed) needsReflow('两段母线未按方案水平排列，不能直接扩建');
      issues.push('现有两段母线未按方案水平排列。仅补缺会保留原布局，调整布局请使用重排。');
    }
    if (fixed) return index(targets.filter(e=>role(e)!=='lead').map(e=>before.get(e.id)));
  }
  const place=(obj,dx,dy)=>{
    const old=before.get(obj.id);
    const next=old && !selected ? old : shift(obj,dx,dy);
    result.set(obj.id,next);
    offsets.set(byOwner(obj),[next.x-obj.x,next.y-obj.y]);
  };
  const obstacles=scene.elements.flatMap(boxes);
  if (obstacles.length>30000) fail('原图线段过多，请拆分画面后添加间隔。');
  for (const [i,section] of plan.sections.entries()) {
    const ideal=byNode.get(section.nodeId),bus=buses[i];
    const feeders=section.feeders.filter(f=>!selected || selected.has(f.breakerId));
    if (selected && !feeders.length) continue;
    if (!bus || bus.kind!=='busbar' || bus.rotation%360) needsReflow('缺少水平母线或当前画面尚未按方案排布');
    const left=plan.sections.length===2 && i===0;
    const step=left?-1:1,inner=b=>left?b.x+b.width:b.x;
    const dx=inner(bus)-inner(ideal),dy=cy(bus)-cy(ideal);
    const start=inner(bus)+step*standardTapInset;
    const reserved=new Set(),pending=[];
    if (!selected) {
      const extending=section.spares || feeders.some(f=>!before.has(byDevice.get(f.isolatorId).id));
      const width=extending?Math.max(bus.width,ideal.width):bus.width;
      const next=width===bus.width?bus:{...bus,width,x:inner(bus)-(left?width:0)};
      result.set(bus.id,next);
      offsets.set(byOwner(ideal),[dx,dy]);
      const inc=section.incoming;
      if (inc) {
        place(byDevice.get(inc.equipmentId),dx,dy);
        place(byNode.get(inc.sourceId),dx,dy);
      }
      if (plan.tieId && i===0) place(byDevice.get(plan.tieId),dx,dy);
    }
    for (const f of feeders) {
      const members=[byDevice.get(f.isolatorId),byNode.get(f.middleId),byDevice.get(f.breakerId),byNode.get(f.endId)];
      const tap=leads.get(f.isolatorId).find(e=>toBus(e,bus));
      const anchor=before.get(tap.id)?.endAnchor;
      if (selected && (!anchor || members.some(m=>!before.has(m.id)) ||
          [f.isolatorId,f.breakerId].some(id=>leads.get(id).some(e=>!before.has(e.id)))))
        fail(f.breakerId+' 间隔未完整上图，请先补缺。');
      const onPage=members.find(m=>before.has(m.id));
      if (!onPage) {pending.push(members);continue;}
      if (anchor && anchor.elementId!==bus.id) fail(f.isolatorId+' 的原接入母线已变化，请先执行图模同步。');
      const px=anchor ? anchorPosition(bus,anchor).x : cx(before.get(onPage.id));
      reserved.add(Math.round((px-start)/(step*standardPitch)));
      for (const e of members) place(e,px-cx(members[0]),dy);
    }
    if (!pending.length) continue;
    const capacity=Math.floor((result.get(bus.id).width-2*standardTapInset+1e-5)/standardPitch)+1;
    let slot=0;
    for (const members of (left?pending.reverse():pending)) {
      let ok=false;
      const bounds=targets.filter(e=>members.some(m=>byOwner(m)===byOwner(e)) && !e.points).map(elementBounds);
      while (slot<capacity) {
        const n=slot++;
        if (reserved.has(n)) continue;
        const shiftX=start+n*step*standardPitch-cx(members[0]);
        const rect={left:Math.min(...bounds.map(b=>b.left))+shiftX-2,
          right:Math.max(...bounds.map(b=>b.right))+shiftX+2,
          top:bus.y+bus.height+1,bottom:Math.max(...bounds.map(b=>b.bottom))+dy+2};
        if (obstacles.some(b=>touches(rect,b))) continue;
        for (const e of members) place(e,shiftX,dy);
        ok=true;break;
      }
      if (!ok) needsReflow(members[0].equipmentId+' 间隔没有连续的整列空间');
    }
  }
  for (const e of targets) {
    if (!label(e)) continue;
    const host=hosts.get(byOwner(e));
    if (!result.has(host.id)) continue;
    result.set(e.id,!selected && before.has(e.id)?before.get(e.id):shift(e,...offsets.get(byOwner(e))));
  }
  return result;
}

// An unchanged tap is defined by its world coordinates. Reusing busRatio
// after a length change would move every attached lead, including manual ones.
function fixedRoute(e,before,after) {
  let next=e;
  for (const key of ends) {
    const anchor=e[key],host=after.get(anchor?.elementId);
    if (!host || before.get(host.id)===host) continue;
    const original=anchorPosition(before.get(host.id),anchor);
    if (same(original,anchorPosition(host,anchor))) continue;
    if (host.kind!=='busbar' || host.rotation%360 || !near(original.y,cy(host))) return null;
    const t=(original.x-host.x)/host.width;
    if (t< -1e-9 || t>1+1e-9) return null;
    next={...next,[key]:{...anchor,busRatio:Math.min(1,Math.max(0,t))}};
  }
  return next;
}

function moved(e,prior) {
  if (!prior) return true;
  return e.x!==prior.x || e.y!==prior.y || e.width!==prior.width || e.height!==prior.height ||
    e.rotation!==prior.rotation || !semanticEqual(e.points,prior.points);
}

function mergeShape(e,prior,issues) {
  if (!prior) return e;
  const {x,y,width,height,rotation}=e;
  const next={...prior,x,y,width,height,rotation};
  if (label(prior) && prior.text!==prior.primaryRef.baseText) {
    issues.push('保留手工标签“'+prior.text+'”。');
  } else if (label(prior)) {
    next.primaryRef=e.primaryRef;
    next.text=e.text;
  }
  return semanticEqual(prior,next)?prior:next;
}

function meetsOnlyAtNode(a,b) {
  if (a.e.kind!=='wire' || b.e.kind!=='wire') return false;
  for (const k of ends) {
    const anchor=a.e[k];
    if (!anchor || anchor.busRatio!==undefined || !ends.some(l=>semanticEqual(anchor,b.e[l]))) continue;
    const point=a.e.points.at(k==='startAnchor'?0:-1);
    const x=a.e.x+point.x,y=a.e.y+point.y;
    // A shared junction permits exactly one point of contact. It cannot
    // excuse duplicate or overlapping conductors for the rest of the run.
    if (a.parts.every(p=>b.parts.every(q=>!touches(p,q) ||
        near(Math.max(p.left,q.left),x) && near(Math.min(p.right,q.right),x) &&
        near(Math.max(p.top,q.top),y) && near(Math.min(p.bottom,q.bottom),y)))) return true;
  }
  return false;
}

// Validate only pairs affected by this edit. Pre-existing manual overlays do
// not need to be redrawn to append a remote bay.
function checkSpace(elements,before,parallel) {
  const crossings=parallel ? parallelBusCrossings(elements) : new Map();
  const rows=elements.map(e=>({e,parts:boxes(e),changed:moved(e,before.get(e.id))}));
  if (rows.reduce((n,r)=>n+r.parts.length,0)>30000) fail('原图线段过多，请拆分画面后更新。');
  const attached=(a,b)=>ends.some(k=>a[k]?.elementId===b.id);
  for (const [i,a] of rows.entries()) {
    if (!a.changed) continue;
    const item=a.e;
    for (const [j,b] of rows.entries()) {
      if (i===j || b.changed && i>j || attached(item,b.e) || attached(b.e,item)) continue;
      if (!a.parts.some(p=>b.parts.some(q=>touches(p,q)))) continue;
      if (meetsOnlyAtNode(a,b)) continue;
      if (crossings.get(item.id)?.busId===b.e.id || crossings.get(b.e.id)?.busId===item.id) continue;
      const name=e=>e.equipmentId || e.text || e.primaryRef?.nodeId || e.id;
      fail('“'+name(item)+'”与“'+name(b.e)+'”重叠或交叉，请调整间隔位置、预留空间或拆图。');
    }
  }
}

export function planStandardUpdate(scene,directory,stationId,plan,options) {
  return applyStandardLayout(scene,directory,plan,layoutStandard(directory,stationId,plan),options);
}

export function applyStandardLayout(scene,directory,plan,layout,
  {mode='append',layers=editorLayers(scene),feederIds,align=alignIntervals,route=primaryLead}={}) {
  if (scene.collector || scene.projectId!==directory.projectId) fail('请选择同一工程的普通画面。');
  if (!['append','reflow','local'].includes(mode)) fail('请选择标准成图更新方式。');
  const invalid=validateScene(scene)[0];
  if (invalid) fail(invalid);
  const local=mode==='local',selected=local?new Set(feederIds):null;
  if (local && (!selected.size || plan.sections.flatMap(s=>s.feeders).filter(f=>selected.has(f.breakerId)).length!==selected.size))
    fail('请选择需原位对齐的已有出线间隔。');
  const before=index(scene.elements),changes=[],issues=[...layout.issues];
  let targets=identify(layout.elements,scene);
  const fresh=!targets.some(e=>before.has(e.id));
  const rebuild=mode==='reflow'||fresh && !local;
  if (fresh && !local) targets=placePrimaryDiagram(targets,scene.elements);
  const geometry=rebuild ? index(targets.filter(e=>role(e)!=='lead')) :
    align(scene,targets,plan,selected,issues);
  const leads=targets.filter(e=>role(e)==='lead' && geometry.has(e.startAnchor.elementId));
  const managed=new Set([...geometry.keys(),...leads.map(e=>e.id)]);
  const inconsistencies=primaryIssues(scene,directory).filter(i=>i.severity==='error' && managed.has(i.elementId));
  if (inconsistencies.length) fail('当前接线与模型不一致，请先执行图模同步。'+inconsistencies[0].message);
  const after=new Map(before);
  for (const e of geometry.values()) after.set(e.id,mergeShape(e,before.get(e.id),issues));
  if (mode!=='append' || plan.sections.some(s=>s.feeders.some(f=>f.tailId)))
    followStandardMeasurements(before,after,plan);
  const equipment=new Map(directory.equipment.map(d=>[d.equipmentId,d]));
  const nodes=new Map(directory.primaryWiring.nodes.map(n=>[n.nodeId,n]));
  const devices=new Map(directory.primaryWiring.devices.map(d=>[d.equipmentId,d]));
  const name=e=>(equipment.get(e.equipmentId)||nodes.get(e.primaryRef?.nodeId))?.name || e.id;
  const hosts=[...after.values()].filter(e=>e.kind!=='wire');
  const manual=scene.elements.filter(e=>e.kind==='wire' && !e.primaryRef);
  for (const ideal of leads) {
    const old=before.get(ideal.id);
    if (!old && manual.some(e=>ends.some(k=>sameWireAnchor(e[k],ideal.startAnchor))))
      fail(name(ideal)+' 的 T'+ideal.startAnchor.terminal+' 已有手工接线，请先核对，避免引线重叠或重复接入。');
    if (old && mode==='append') {
      const kept=fixedRoute(old,before,after);
      if (!kept) needsReflow(name(old)+' 的原有引线无法保留');
      after.set(old.id,kept);
      continue;
    }
    let wire=ideal;
    if (!rebuild) {
      const device=after.get(ideal.startAnchor.elementId),node=after.get(ideal.endAnchor.elementId);
      const t=devices.get(device.equipmentId).terminals.find(v=>v.terminalId===ideal.primaryRef.terminalId);
      // The template tap belongs to the template width and lane order.
      // For a new column project its actual pin. Local alignment keeps
      // the selected feeder's old tap even on an extended or spare bus.
      wire=route(device,t,node,hosts,{...ideal,endAnchor:old?.endAnchor});
    }
    if (old) {
      const {x,y,width,height,points,startAnchor,endAnchor}=wire;
      wire={...old,x,y,width,height,points,startAnchor,endAnchor};
    }
    after.set(wire.id,wire);
  }
  const affectedGroups=new Set();
  const lockedGroups=new Set(scene.elements.filter(e=>e.groupId && layers.protectedIds.has(e.id)).map(e=>e.groupId));
  for (const e of geometry.values()) {
    const old=before.get(e.id);
    if (!old && lockedGroups.has(e.groupId)) fail('新增图元会修改受保护的分组，请先显示并解锁相关图层。');
    if (old?.groupId && moved(e,old)) affectedGroups.add(old.groupId);
  }
  for (const e of scene.elements) {
    if (managed.has(e.id)) continue;
    if (affectedGroups.has(e.groupId)) fail('重排会拆开有其他成员的分组，请核对分组。');
    if (e.kind!=='wire') continue;
    const retained=fixedRoute(e,before,after);
    if (!retained) fail(name(e)+' 的外部接线会随设备移动，请先处理原图接线。');
    after.set(e.id,retained);
  }
  let next={...scene,elements:[...after.values()]};
  if (after.size>before.size) next=placeOnCurrentLayer(scene,next,layers);
  for (const e of next.elements) {
    const old=before.get(e.id);
    if (semanticEqual(e,old)) continue;
    const lead=role(e)==='lead',changed=moved(e,old);
    const action=!old ? lead?'接入':label(e)?'补标签':'新增' :
      !changed ? e.kind==='wire'?'保留抽头':'改名' : e.groupId?.startsWith('std-')?'移动量测':mode==='append'?'延长母线':'重排';
    const detail=lead ? name(e)+' · T'+e.startAnchor.terminal+' → '+nodes.get(e.primaryRef.nodeId).name :
      !role(e) && standardMeasurementRole(e) ? name(e)+' · '+e.bindingSlot.label : name(e);
    changes.push({action,elementId:e.id,detail,confirm:!!old && changed});
    if (!changed) continue;
    const box=elementBounds(e);
    if (box.left<0 || box.top<0) needsReflow(name(e)+' 向外扩展的空间不足');
    next.width=Math.max(next.width,Math.ceil(box.right)+24);
    next.height=Math.max(next.height,Math.ceil(box.bottom)+24);
  }
  if (next.width>10000 || next.height>10000) fail('超出 10000 × 10000 画布，请缩小范围或拆图。');
  ensureSamePorts(scene,next);
  const error=protectedEditError(scene,next,layers) || validateScene(next)[0];
  if (error) fail(error);
  if (changes.length) checkSpace(next.elements,before,plan.templateId==='double');
  const count=kind=>[...geometry.values()].filter(e=>role(e)===kind).length;
  return {scene:changes.length?next:scene,changes,issues,requiresReview:changes.some(c=>c.confirm),
    unchanged:leads.filter(e=>semanticEqual(before.get(e.id),after.get(e.id))).length,
    connected:leads.length,terminalCount:leads.length,deviceCount:count('device'),nodeCount:count('node')};
}
