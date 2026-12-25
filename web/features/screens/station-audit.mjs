import {atStation,schemeDrift} from './scheme-versions.mjs';
import {stationWiring} from '../equipment/primary-wiring.mjs';
import {semanticEqual} from './common-selection-value.mjs';
import {auditEquipment} from './equipment-audit.mjs';
import {ports,reciprocal} from './electrical-model.mjs';
import {embeds} from './scene-composition.mjs';
import {validatePrimaryReferences} from './primary-references.mjs';
import {validateWireAnchors} from './wire-anchors.mjs';

const index = (items,key) => new Map(items.map(item => [item[key],item]));
const pinKey = (owner,id) => owner+'/'+id;
function add(map,key,value) {
  if (!map.has(key)) map.set(key,new Set());
  map.get(key).add(value);
}

function inventory(directory,stationId) {
  const wiring = stationWiring(directory,stationId);
  return {
    devices:index(wiring.devices,'equipmentId'),nodes:index(wiring.nodes,'nodeId'),
    equipment:index(directory.equipment.filter(d => d.stationId===stationId),'equipmentId')
  };
}

// A changed terminal is visible not only on device sheets but also on old
// and new bus sheets. Node identities never come from captions or positions.
function modelChanges(previous,current) {
  const devices = new Map(), nodes = new Map();
  for (const id of new Set([...previous.nodes.keys(),...current.nodes.keys()])) {
    const a = previous.nodes.get(id), b = current.nodes.get(id);
    if (!semanticEqual(a,b)) add(nodes,id,(b || a).name+' · 节点'+(!a?'新增':!b?'移除':'变更'));
  }
  for (const id of new Set([...previous.equipment.keys(),...current.equipment.keys()])) {
    const old = previous.equipment.get(id), next = current.equipment.get(id);
    const name = (next || old).name;
    if (!semanticEqual(old,next)) add(devices,id,name+' · 目录设备变更');
    const a = previous.devices.get(id), b = current.devices.get(id);
    if (a?.kind !== b?.kind) add(devices,id,name+' · 一次设备'+(!a?'新增':!b?'移除':'换型'));
    const before = index(a?.terminals || [],'terminalId'), after = index(b?.terminals || [],'terminalId');
    for (const tid of new Set([...before.keys(),...after.keys()])) {
      const from = before.get(tid), to = after.get(tid);
      if (semanticEqual(from,to)) continue;
      const detail = name+' · T'+(to || from).number+' '+
        (from?.nodeId === to?.nodeId ? '端子变更' :
          (previous.nodes.get(from?.nodeId)?.name || '未接线')+' → '+(current.nodes.get(to?.nodeId)?.name || '未接线'));
      add(devices,id,detail);
      if (from?.nodeId) add(nodes,from.nodeId,detail);
      if (to?.nodeId) add(nodes,to.nodeId,detail);
    }
  }
  return {devices,nodes};
}

// Each electrical component is traversed once. Embed parents depend on their
// children visually, but a child cannot energize the parent's separate ports.
function impactGraph(before,after) {
  const peers = new Map(), parents = new Map(), direct = new Map();
  for (const scene of new Set([...before.values(),...after.values()])) {
    for (const e of ports(scene)) if (before.has(e.linkScreenId)) {
      add(peers,scene.screenId,e.linkScreenId);
      add(peers,e.linkScreenId,scene.screenId);
    }
    for (const e of embeds(scene)) if (before.has(e.linkScreenId)) add(parents,e.linkScreenId,scene.screenId);
  }
  function walk(seeds,edges,visit) {
    const reached = new Set(seeds);
    for (const id of reached) for (const other of edges.get(id) || []) {
      if (reached.has(other)) continue;
      reached.add(other);
      visit?.(id,other);
    }
    return reached;
  }
  function impacts() {
    const found = new Map();
    for (const [screenId,reasons] of direct)
      found.set(screenId,{screenId,kind:'direct',reasons:[...reasons],via:[]});
    function visit(kind) {
      return (id,screenId) => {
        const name = after.get(id).name;
        found.set(screenId,{screenId,kind,via:[...found.get(id).via,id],
          reasons:[kind==='port'?'与“'+name+'”存在跨图接线':'嵌入受影响画面“'+name+'”']});
      };
    }
    const electrical = walk(direct.keys(),peers,visit('port'));
    walk(electrical,parents,visit('embed'));
    return [...found.values()];
  }
  return {mark:(id,reason) => add(direct,id,reason),impacts,connected:ids => walk(ids,peers)};
}

function snapshots(records,projectId,proposed) {
  const before = new Map(), after = new Map();
  if (records.length>100) throw new Error('画面数量超过当前工程上限。');
  for (const record of records) {
    const {screenId} = record.scene;
    const next = proposed.has(screenId) ? proposed.get(screenId) : record.scene;
    if (!screenId || before.has(screenId) || next?.screenId!==screenId ||
        record.scene.projectId!==projectId || next.projectId!==projectId ||
        record.revisionId!==records[0].revisionId || record.revisionRowVersion!==records[0].revisionRowVersion)
      throw new Error('画面重复或不属于同一工程草稿版本，请重新读取。');
    before.set(screenId,record.scene);
    after.set(screenId,next);
  }
  for (const id of proposed.keys()) if (!before.has(id)) throw new Error('拟改画面未在本次读取范围内。');
  return {before,after};
}

// A symbol is assigned only by its stable references. In a multi-station
// drawing a retired node is still attributable via an explicitly anchored lead.
function ownership(directory,candidate,previous,current,scenes) {
  if (directory.stations.length===1 && candidate.stations.length===1)
    return e => !!(e.equipmentId || e.primaryRef);
  const members = new Set(), retired = new Map();
  for (const model of [previous,current]) {
    for (const id of model.equipment.keys()) members.add('d/'+id);
    for (const id of model.nodes.keys()) members.add('n/'+id);
  }
  const knownDevice = new Set([...directory.equipment,...candidate.equipment].map(d => d.equipmentId));
  const knownNode = new Set([...(directory.primaryWiring?.nodes || []),...(candidate.primaryWiring?.nodes || [])].map(n => n.nodeId));
  for (const scene of scenes) for (const e of scene.elements) {
    if (e.primaryRef?.role!=='lead') continue;
    const d = e.equipmentId, n = e.primaryRef.nodeId;
    if (!knownNode.has(n)) add(retired,'d/'+d,'n/'+n);
    if (!knownDevice.has(d)) add(retired,'n/'+n,'d/'+d);
  }
  // Resolve chains of retired members independent of drawing and layer order.
  for (const id of members) for (const neighbor of retired.get(id) || []) members.add(neighbor);
  return e => !!(e.equipmentId && members.has('d/'+e.equipmentId) ||
    e.primaryRef?.nodeId && members.has('n/'+e.primaryRef.nodeId));
}

const slotOnly = new Set(['pending','requiredSlot','unavailablePoint','slotType','slotUnit','noSource','multipleSources']);
// auditEquipment already implements the old slot and binding rules. Retain
// complete collector groups and their dependency on the explicit group anchor.
function inspectMembers(scene,candidate,owns,points,seenSlots,report) {
  const elements = scene.elements.filter(e => owns(e));
  const ids = new Set(elements.map(e => e.equipmentId).filter(Boolean));
  let view = {...scene,elements};
  if (scene.collector) {
    const groups = new Set(elements.map(e => e.groupId).filter(Boolean));
    view = {...scene,elements:scene.elements.filter(e => groups.has(e.groupId) || owns(e)),
      collector:{...scene.collector,devices:scene.collector.devices.filter(d => groups.has(d.groupId))}};
  }
  const {issues} = auditEquipment(view,candidate,points || new Map(),ids);
  for (const issue of issues) {
    if (issue.severity==='info' || issue.code==='missingLead') continue;
    if (!points && ['unavailablePoint','unavailableBinding'].includes(issue.code)) continue;
    if (slotOnly.has(issue.code)) {
      const key = [issue.equipmentId,issue.slotId,issue.code].join('/');
      if (seenSlots.has(key)) continue;
      seenSlots.add(key);
    }
    report(issue);
  }
}

function assessCoverage(model,devices,nodes,leads,conflicts,report) {
  const attached = new Set();
  let leadCount = 0, covered = 0, present = 0, drawnNodes = 0;
  for (const [id,device] of model.devices) {
    const name = model.equipment.get(id).name;
    const location = devices.get(id);
    const warn = (code,message) => report({...location,equipmentId:id,code,message,severity:'warning'});
    if (!location) warn('missingPrimaryDevice',name+' · 全站画面中未找到一次设备图元。');
    else present++;
    if (!device.terminals.some(t => t.nodeId)) warn('isolatedDevice',name+' · 所有一次端子均未接线。');
    for (const t of device.terminals) {
      if (!t.nodeId) continue;
      attached.add(t.nodeId);
      leadCount++;
      const group = leads.get(pinKey(id,t.terminalId));
      if (!group) warn('missingLead',name+' · T'+t.number+' 已在模型接线，全站画面中未找到引线。');
      else if (group.every(l => !conflicts.has(l) && l.ref.nodeId===t.nodeId && l.number===t.number)) covered++;
    }
  }
  for (const [nodeId,n] of model.nodes) {
    const location = nodes.get(nodeId);
    if (!location) report({nodeId,code:'missingNode',severity:'warning',message:n.name+' · 全站画面中未找到连接节点。'});
    else drawnNodes++;
    if (!attached.has(nodeId)) report({...location,nodeId,code:'isolatedNode',severity:'warning',
      message:n.name+' · 模型中尚无端子接入此节点。'});
  }
  return {devices:present,deviceCount:model.devices.size,nodes:drawnNodes,nodeCount:model.nodes.size,leads:covered,leadCount};
}

function conflictingLeads(leads,model,report) {
  const byNumber = new Map(), conflicts = new Set();
  for (const entries of leads.values()) {
    for (const item of entries) add(byNumber,pinKey(item.equipmentId,item.number),item);
    if (entries.some(l => l.ref.nodeId!==entries[0].ref.nodeId || l.number!==entries[0].number))
      for (const l of entries) conflicts.add(l);
  }
  for (const entries of byNumber.values()) {
    if (new Set([...entries].map(l => l.ref.terminalId)).size>1)
      for (const l of entries) conflicts.add(l);
  }
  for (const {screenId,elementId,equipmentId,number,ref} of conflicts) {
    const title = model.equipment.get(equipmentId)?.name || equipmentId;
    const target = model.nodes.get(ref.nodeId)?.name || ref.nodeId;
    report({screenId,elementId,equipmentId,code:'terminalConflict',severity:'error',
      message:title+' · T'+number+' 的端子标识、编号或接入节点在多张图上不一致，本图接入“'+target+'”。'});
  }
  return conflicts;
}

// Inputs are authorized, decoded drafts. The baseline is used for attribution
// and impact only. Every finding describes the proposed end state.
export function auditStation(records,directory,stationId,options={}) {
  const {candidate=directory,proposed=new Map(),points} = options;
  if (!directory.projectId || directory.projectId!==candidate.projectId ||
      !candidate.stations.some(s => s.stationId===stationId))
    throw new Error('请选择同一工程中的有效站点。');
  const {before,after} = snapshots(records,directory.projectId,proposed);
  const previous = inventory(directory,stationId), current = inventory(candidate,stationId);
  const changes = modelChanges(previous,current), graph = impactGraph(before,after);
  const owns = ownership(directory,candidate,previous,current,new Set([...before.values(),...after.values()]));
  const issues = [], screenIds = [], seenSlots = new Set();
  const devices = new Map(), nodes = new Map(), leads = new Map();
  function report(issue) {
    issues.push({screenId:'',elementId:'',...issue});
    if (issue.screenId && issue.severity==='error') graph.mark(issue.screenId,issue.message);
  }
  for (const instance of atStation(candidate,stationId)) {
    const drift=schemeDrift(candidate,instance);
    for (const item of drift.changes) report({code:'schemeDrift',severity:'warning',equipmentId:item.equipmentId,
      message:instance.name+' · '+item.detail+'。标准方案与实际接线已不同，升级前请重新核对。'});
  }
  for (const [screenId,scene] of after) {
    const origin = before.get(screenId);
    let related = false;
    for (const sheet of new Set([origin,scene])) {
      if (sheet.cadBackground?.stationId===stationId) related = true;
      for (const e of sheet.elements) {
        if (!owns(e)) continue;
        related = true;
        for (const detail of changes.devices.get(e.equipmentId) || []) graph.mark(screenId,detail);
        for (const detail of changes.nodes.get(e.primaryRef?.nodeId) || []) graph.mark(screenId,detail);
      }
    }
    if (!related) continue;
    screenIds.push(screenId);
    if (!semanticEqual(scene,origin)) graph.mark(screenId,'本图有待保存的变更。');
    if (scene.cadBackground?.stationId===stationId && scene.cadBackground.areaId &&
        !candidate.areas.some(a => a.stationId===stationId && a.areaId===scene.cadBackground.areaId))
      report({screenId,code:'missingArea',severity:'error',message:'底图引用的区域不属于当前站点。'});

    const invalid = new Set();
    function invalidMember(path,message) {
      const element = scene.elements[Number(path.match(/\[(\d+)\]/)?.[1])];
      if (!element || !owns(element) || invalid.has(element.id)) return;
      invalid.add(element.id);
      report({screenId,elementId:element.id,code:'invalidPrimaryRef',message,severity:'error'});
    }
    validatePrimaryReferences(scene,invalidMember);
    validateWireAnchors(scene.elements,invalidMember);
    const included = e => !invalid.has(e.id) && owns(e);
    inspectMembers(scene,candidate,included,points,seenSlots,item => {
      const name = current.equipment.get(item.equipmentId)?.name || item.equipmentId;
      report({screenId,...item,message:name ? name+' · '+item.message : item.message});
    });
    for (const e of scene.elements) {
      if (!e.primaryRef || !included(e)) continue;
      const {equipmentId,primaryRef:ref} = e;
      const position = {screenId,elementId:e.id};
      if (ref.role==='device') devices.set(equipmentId,position);
      if (ref.role==='node') nodes.set(ref.nodeId,position);
      if (ref.role!=='lead') continue;
      const key = pinKey(equipmentId,ref.terminalId);
      if (!leads.has(key)) leads.set(key,[]);
      leads.get(key).push({...position,equipmentId,ref,number:e.startAnchor.terminal});
      if (current.equipment.has(equipmentId)!==current.nodes.has(ref.nodeId) &&
          candidate.equipment.some(d => d.equipmentId===equipmentId) &&
          candidate.primaryWiring?.nodes.some(n => n.nodeId===ref.nodeId))
        report({...position,equipmentId,code:'crossStation',severity:'error',message:'一次引线跨站接入，需改用互指的跨图端口。'});
    }
  }
  const conflicts = conflictingLeads(leads,current,report);
  const coverage = assessCoverage(current,devices,nodes,leads,conflicts,report);
  for (const screenId of graph.connected(screenIds)) {
    const scene = after.get(screenId);
    for (const e of ports(scene)) {
      const peer = after.get(e.linkScreenId);
      if (reciprocal(scene,e,peer)) continue;
      report({screenId,elementId:e.id,code:'invalidPort',severity:'error',message:peer ?
        '与“'+peer.name+'”的端口未互指或额定电压不一致。' : '未找到跨图端口对应的画面，请核对画面和读取权限。'});
    }
    for (const e of embeds(scene)) if (!after.has(e.linkScreenId))
      report({screenId,elementId:e.id,code:'missingEmbed',severity:'error',message:'未找到嵌入的子画面，请核对画面和读取权限。'});
  }
  return {issues,impacts:graph.impacts(),screenIds,coverage};
}

// Connectivity here concerns the screen links. Switch positions, supply and
// measured voltage are deliberately outside this design-time comparison.
export function portImpact(records,updates) {
  const root=updates[0]?.scene, proposed=new Map(updates.map(d=>[d.scene.screenId,d.scene]));
  if (proposed.size!==2 || updates.length!==2) throw new Error('跨图接线需要两张不同的画面。');
  const {before,after}=snapshots(records,root.projectId,proposed);
  for (const row of updates) {
    const old=records.find(r=>r.scene.screenId===row.scene.screenId);
    if (row.rowVersion!==old.rowVersion || row.revisionId!==old.revisionId ||
        row.revisionRowVersion!==old.revisionRowVersion) throw new Error('接线预览版本已变化，请重新读取。');
    for (const e of ports(row.scene)) if (!reciprocal(row.scene,e,after.get(e.linkScreenId)))
      throw new Error('预览中的跨图端口没有互指或电压不一致。');
  }
  const graph=impactGraph(before,after);
  const reachable=map=>impactGraph(map,map).connected([root.screenId]);
  const old=reachable(before), next=reachable(after);
  for (const id of proposed.keys()) graph.mark(id,'两端画面将同时保存');
  const impacts=graph.impacts().map(i=>({...i,name:before.get(i.screenId).name,
    path:[...i.via,i.screenId].map(id=>before.get(id).name),
    change:old.has(i.screenId)===next.has(i.screenId)?'':next.has(i.screenId)?'新增通路':'失去通路'}));
  return {before:old.size-1,after:next.size-1,impacts};
}
