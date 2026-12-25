import {newStableId} from '../equipment/model.mjs';
import {recognizeStandard} from './standard-schemes.mjs';
import {standardMeasurementRole} from './standard-markers.mjs';
import {semanticEqual} from './common-selection-value.mjs';

export const schemeTitles={single:'单母线',sectioned:'单母线分段',double:'双母线',
  innerBridge:'内桥接线',outerBridge:'外桥接线'};
export const bayTitles={bus:'母线',incoming:'进线',feeder:'出线',tie:'母联 / 分段',bridge:'桥断路器',
  transformer:'主变',pt:'电压互感器',earth:'接地支路'};
export const roleTitles={breaker:'断路器',isolator:'母线隔离开关',selectorB:'Ⅱ母隔离开关',
  lineIsolator:'线路侧隔离开关',transformer:'主变',fuse:'熔断器',pt:'电压互感器',earth:'接地开关'};
const index=(items,key)=>new Map(items.map(item=>[item[key],item]));
const fail=message=>{throw Error(message);};
export const schemeDevices=scheme=>scheme.bays.flatMap(b=>b.devices);
export const schemeNodes=scheme=>scheme.bays.flatMap(b=>b.nodes);
export const bayTitle=b=>b.kind==='feeder'?b.name+' 回':b.name;
export const atStation=(directory,id)=>(directory.primaryWiring?.schemes || []).filter(s=>s.stationId===id);

export function replaceScheme(directory,scheme) {
  const w=directory.primaryWiring;
  const schemes=[...w.schemes || []];
  const i=schemes.findIndex(s=>s.instanceId===scheme.instanceId);
  if (i<0) schemes.push(scheme);
  else schemes[i]=scheme;
  return {...directory,primaryWiring:{...w,schemes}};
}

// Only confirmed owner-scoped slots are portable. The point, acquisition
// source, state map, graphics and manual overrides remain screen-local.
export function withSchemeSlots(scheme,scene,directory) {
  const devices=index(directory.equipment,'equipmentId'),byOwner=new Map();
  for (const e of scene.elements) {
    const role=standardMeasurementRole(e);
    if (!role || !e.binding) continue;
    const id=e.equipmentId,slotId=e.bindingSlot.key;
    if (!devices.get(id)?.pointBindings.some(b=>b.slotId===slotId && b.pointId===e.binding.pointId)) continue;
    if (!byOwner.has(id)) byOwner.set(id,new Map());
    const refs=byOwner.get(id);
    if (refs.has(role) && refs.get(role)!==slotId) refs.set(role,null);
    else refs.set(role,slotId);
  }
  function capture(device) {
    const current=byOwner.get(device.equipmentId);
    if (!current) return device;
    const slots=[...device.slots || []];
    for (const [role,slotId] of current) {
      if (!slotId || slots.some(s=>s.role===role || s.slotId===slotId)) continue;
      slots.push({role,slotId});
    }
    return slots.length?{...device,slots}:device;
  }
  return {...scheme,bays:scheme.bays.map(b=>({...b,devices:b.devices.map(capture)}))};
}

// Adopt only structures uniquely recognized from the existing primary
// terminals. A scene can supply order and display slots but never a wire.
export function adoptStandard(directory,stationId,scene,name) {
  const plan=recognizeStandard(directory,stationId);
  if (!plan || !plan.sections.some(s=>s.feeders.length || s.incoming) && !plan.tieId)
    fail('本站暂无可唯一识别的 10 kV 单母线或分段接线。');
  const assigned=new Set(atStation(directory,stationId).flatMap(schemeDevices).map(d=>d.equipmentId));
  if ([plan.tieId,...plan.sections.flatMap(s=>[s.incoming?.equipmentId,...s.feeders.flatMap(f=>[f.breakerId,f.isolatorId])])]
    .some(id=>assigned.has(id))) fail('已识别的设备已有方案记录，请直接选择原方案。');
  const devices=index(directory.primaryWiring.devices,'equipmentId');
  const templateId=plan.sections.length===2?'sectioned':'single';
  const bays=[];
  const add=(kind,section,title,nodes={},selected={})=>{
    bays.push({bayId:newStableId('bay'),kind,section,name:title,version:1,spares:0,
      nodes:Object.entries(nodes).map(([role,nodeId])=>({role,nodeId})),
      devices:Object.entries(selected).map(([role,equipmentId])=>({role,equipmentId,
        terminals:[...devices.get(equipmentId).terminals].sort((a,b)=>a.number-b.number)
          .map(({terminalId,nodeId})=>({terminalId,nodeId}))}))});
  };
  const columns=new Map(scene.elements.filter(e=>e.primaryRef?.role==='device').map(e=>[e.equipmentId,e.x+e.width/2]));
  for (const [i,s] of plan.sections.entries()) {
    add('bus',i,s.name,{bus:s.nodeId});
    if (s.incoming) add('incoming',i,(i+1)+' 号进线',{source:s.incoming.sourceId},{breaker:s.incoming.equipmentId});
    const order=[...s.feeders];
    if (order.every(f=>columns.has(f.breakerId))) order.sort((a,b)=>columns.get(a.breakerId)-columns.get(b.breakerId));
    for (const f of order) add('feeder',i,String(f.number),{middle:f.middleId,end:f.endId},
      {isolator:f.isolatorId,breaker:f.breakerId});
  }
  if (plan.tieId) add('tie',0,'分段开关',{},{breaker:plan.tieId});
  return withSchemeSlots({schemaVersion:1,stationId,instanceId:newStableId('scheme'),templateId,
    version:1,name:name?.trim() || '10 kV '+schemeTitles[templateId],bays},scene,directory);
}

// Bidirectional, one-to-one remapping of the entire template graph. A split
// or merged junction cannot be accepted as a harmless change of identity.
export function schemeDrift(directory,scheme) {
  const {nodes,devices}=directory.primaryWiring;
  const live=index(nodes,'nodeId'),wired=index(devices,'equipmentId');
  const forward=new Map(),reverse=new Map(),changes=[];
  let conflict='';
  for (const b of scheme.bays) for (const d of b.devices) {
    const device=wired.get(d.equipmentId);
    for (const t of d.terminals) {
      const pin=device?.terminals.find(p=>p.terminalId===t.terminalId);
      const old=live.get(t.nodeId),now=live.get(pin?.nodeId);
      const title=bayTitle(b)+' · '+d.equipmentId+' · T'+(pin?.number || '?');
      if (pin?.nodeId!==t.nodeId)
        changes.push({bayId:b.bayId,equipmentId:d.equipmentId,terminalId:t.terminalId,
          detail:title+'　'+(old?.name || t.nodeId)+' → '+(now?.name || '未接')});
      if (!old || !now || old.kind!==now.kind || now.stationId!==scheme.stationId || old.voltageV!==now.voltageV ||
          forward.has(t.nodeId) && forward.get(t.nodeId)!==pin.nodeId ||
          reverse.has(pin.nodeId) && reverse.get(pin.nodeId)!==t.nodeId) {
        conflict ||= title+' 的节点已拆分、合并、断开或改变类型与电压，请先核对一次接线。';
        continue;
      }
      forward.set(t.nodeId,pin.nodeId);
      reverse.set(pin.nodeId,t.nodeId);
    }
  }
  const mapped=n=>({...n,nodeId:forward.get(n.nodeId) || n.nodeId});
  const updated=conflict?null:{...scheme,bays:scheme.bays.map(b=>({...b,nodes:b.nodes.map(mapped),
    devices:b.devices.map(d=>({...d,terminals:d.terminals.map(mapped)}))}))};
  return {changes,conflict,updated};
}

export function editScheme(directory,scheme,{upgradeIds=new Set(),name=scheme.name}={}) {
  const {nodes,devices}=directory.primaryWiring;
  const live=index(nodes,'nodeId'),wired=index(devices,'equipmentId'),owner=index(directory.equipment,'equipmentId');
  const drift=schemeDrift(directory,scheme);
  if (drift.changes.length) fail(drift.conflict || '一次接线与保存的方案有差异，请先确认现有接线。');
  let selected=0;
  const bays=scheme.bays.map(b=>{
    const locations=b.nodes.map(n=>{
      const {name,kind,voltageV}=live.get(n.nodeId);
      return {...n,name,kind,voltageV};
    });
    const members=b.devices.map(d=>({...d,kind:wired.get(d.equipmentId).kind,
      label:roleTitles[d.role] || d.role,code:owner.get(d.equipmentId).code}));
    if (!upgradeIds.has(b.bayId)) return {...b,nodes:locations,devices:members};
    if (b.kind!=='feeder' || b.version!==1) fail(b.name+' 不支持该升级。');
    const endpoint=locations.find(n=>n.role==='end');
    if (!endpoint || endpoint.kind!=='junction') fail(b.name+' 缺少线路侧连接点。');
    const peers=devices.filter(d=>d.terminals.some(t=>t.nodeId===endpoint.nodeId));
    if (peers.length!==1 || peers[0].equipmentId!==members.find(d=>d.role==='breaker')?.equipmentId)
      fail(b.name+' 回线路侧已有其他接线，请先核对或保留此间隔原版本。');
    const tail={role:'tail',nodeId:newStableId('node'),name:b.name+' 线路侧隔离后',kind:'junction',voltageV:endpoint.voltageV};
    locations.push(tail);
    members.push({role:'lineIsolator',kind:'disconnector',code:'QS'+b.name+'L',equipmentId:'',
      label:roleTitles.lineIsolator,terminals:[endpoint,tail].map(n=>({terminalId:'',nodeId:n.nodeId}))});
    selected++;
    return {...b,version:2,nodes:locations,devices:members};
  });
  if (selected!==upgradeIds.size) fail('待升级间隔已变化，请重新选择。');
  return {...scheme,name:name.trim(),version:Math.max(...bays.map(b=>b.version)),bays};
}

export function versionChanges(previous,scheme,directory) {
  const rows=[];
  const title=s=>s.name+' · '+schemeTitles[s.templateId]+' v'+s.version;
  if (!previous || !scheme || title(previous)!==title(scheme))
    rows.push({action:!previous?'新建方案':!scheme?'解除方案':'方案变更',
      detail:!previous?title(scheme):!scheme?title(previous):title(previous)+' → '+title(scheme)});
  if (!scheme) return rows;
  const before=index(previous?.bays || [],'bayId');
  const nodes=index(directory?.primaryWiring.nodes || [],'nodeId');
  const devices=index(directory?.equipment || [],'equipmentId');
  for (const b of scheme.bays) {
    const old=before.get(b.bayId);
    if (semanticEqual(old,b)) continue;
    const added=b.devices.filter(d=>!old?.devices.some(c=>c.role===d.role));
    const detail=bayTitle(b)+' · '+(old?'v'+old.version+' → ':'')+'v'+b.version;
    const changes=added.map(d=>(roleTitles[d.role] || d.role)+' '+(devices.get(d.equipmentId)?.code || d.equipmentId));
    for (const n of b.nodes) {
      const prior=old?.nodes.find(p=>p.role===n.role);
      if (prior && n.nodeId!==prior.nodeId)
        changes.push((nodes.get(prior.nodeId)?.name || prior.nodeId)+' → '+(nodes.get(n.nodeId)?.name || n.nodeId));
      if (!old && b.kind==='bus') changes.push('母线'+(b.spares?'，预留 '+b.spares+' 列':''));
    }
    for (const d of b.devices) {
      const saved=old?.devices.find(p=>p.equipmentId===d.equipmentId)?.slots || [];
      for (const s of d.slots || []) if (!saved.some(p=>p.role===s.role && p.slotId===s.slotId))
        changes.push((devices.get(d.equipmentId)?.code || d.equipmentId)+' · 槽 '+s.slotId);
    }
    rows.push({action:!old?'新增间隔':old.version!==b.version?'升级间隔':'更新间隔',
      detail:detail+'　'+(changes.join('、') || '端子接点或间隔参数变化'),bayId:b.bayId});
  }
  return rows;
}
