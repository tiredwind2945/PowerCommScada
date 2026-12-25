import {standardMeasurementRole} from './standard-markers.mjs';
import {primaryIssues} from './primary-references.mjs';
import {screenPointLimit, elementReferences} from './collector.mjs';

// Only collector anchor groups inherit equipment identity. A free-form drawing
// group, a repeated caption or a component slot key cannot establish ownership.
function equipmentMembers(scene, report) {
  const elements = new Map(scene.elements.map(e => [e.id,e]));
  const groups = new Map(), members = new Map();
  for (const device of scene.collector?.devices || []) {
    const id = elements.get(device.anchorId)?.equipmentId;
    if (!id) report?.({code:'missingAnchor', severity:'error', equipmentId:'', elementId:device.anchorId,
      message:device.code + ' 的集电组尚未关联设备'});
    else groups.set(device.groupId,id);
  }
  for (const e of scene.elements) {
    const owner = groups.get(e.groupId);
    if (owner && e.equipmentId && owner !== e.equipmentId)
      report?.({code:'groupOwner', severity:'error', equipmentId:e.equipmentId, elementId:e.id,
        message:'图元与所在集电组关联的设备不同'});
    const id = e.equipmentId || owner;
    if (!id) continue;
    if (!members.has(id)) members.set(id,[]);
    members.get(id).push(e);
  }
  return members;
}

const concurrency = 4;
const versionError = () => new Error('点目录和画面草稿的工程、修订或版本不一致，请重新读取。');

// Both the old scene and its proposed replacements must fit in the lookup.
// Search by ID, retain exact matches only (the endpoint also matches names),
// and never use a previous request's point cache across revision/auth changes.
export async function loadModelPoints(client,page,scene,devices,signal) {
  signal?.throwIfAborted();
  if (scene.projectId !== page.projectId || !page.projectId || !page.revisionId || !page.revisionRowVersion)
    throw versionError();
  const needed = new Set(devices.flatMap(d => d.pointBindings.map(b => b.pointId)));
  for (const members of equipmentMembers(scene).values())
    for (const {pointId} of elementReferences(members)) needed.add(pointId);
  const maxIds = screenPointLimit(scene) + 256;
  if (needed.size > maxIds) throw new Error('画面和所选设备合计超过 ' + maxIds + ' 个待查点，请分批选择设备。');
  return loadAuditPoints(client,page,needed,signal,maxIds+64);
}

export async function loadAuditPoints(client,page,needed,signal,maxRequests) {
  signal?.throwIfAborted();
  const points = new Map(), controller = new AbortController();
  const cancel = () => controller.abort(signal.reason);
  signal?.addEventListener('abort',cancel,{once:true});
  let requests = 0;
  async function query(ids,search,pages) {
    let afterPointId = '';
    for (let i = 0; pages === undefined || i < pages; i++) {
      controller.signal.throwIfAborted();
      if (++requests > maxRequests) throw new Error('点目录查询超过本次请求上限，请分批选择设备。');
      const body = await client.points({search,afterPointId,signal:controller.signal});
      controller.signal.throwIfAborted();
      if (body.projectId !== page.projectId || body.revisionId !== page.revisionId
        || body.revisionRowVersion !== page.revisionRowVersion) throw versionError();
      for (const point of body.points) if (needed.has(point.pointId)) points.set(point.pointId,point);
      if (body.nextAfterPointId === null || ids.every(id => points.has(id))) return;
      if (!body.nextAfterPointId || body.nextAfterPointId <= afterPointId)
        throw new Error('点目录分页游标无效，请重新读取。');
      afterPointId = body.nextAfterPointId;
      // Strict ID ordering is checked by the screen client.
      if (afterPointId >= ids.at(-1)) return;
    }
  }
  async function run(tasks) {
    let index = 0;
    await Promise.all(Array.from({length:Math.min(concurrency,tasks.length)},async () => {
      while (index < tasks.length) await tasks[index++]();
    }));
  }
  try {
    // Adjacent equipment codes often share a prefix. Read those pages together,
    // then resolve sparse misses individually, with one shared request budget.
    const families = new Map(), queue = [];
    for (const id of [...needed].sort()) {
      const prefix = id.slice(0,3);
      if (!families.has(prefix)) families.set(prefix,[]);
      families.get(prefix).push(id);
    }
    for (const [prefix,ids] of families) {
      if (ids.length < 8) continue;
      queue.push(async () => {
        try {await query(ids,prefix,Math.ceil(ids.length / 50));}
        catch (e) {
          // A prefix can exceed the server's scan bound for a sparse point
          // scope. Only that limit permits a narrower exact search below.
          if (e.status !== 503 || e.code !== 'SCREEN_POINT_SCAN_LIMIT') throw e;
        }
      });
    }
    await run(queue);
    await run([...needed].filter(id => !points.has(id)).map(id => () => query([id],id)));
    controller.signal.throwIfAborted();
    return points;
  } finally {
    signal?.removeEventListener('abort',cancel);
    controller.abort();
  }
}

const discrete = new Set(['single_point','double_point','enumeration']);
const measurements = new Set(['analog','counter']);

// Keep the element-level checks separate from resolving the desired model. An
// old binding may be stale even when its replacement can be safely proposed.
function inspectElements(members,device,points,collector,report) {
  const definitions = new Set(device.slots.map(s => s.slotId));
  const expected = new Map(device.pointBindings.map(b => [b.slotId,b.pointId]));
  const owned = new Set(expected.values()), seen = new Set(), removed = new Set();
  const values = new Map(), duplicates = new Set();
  for (const e of members) {
    const standardRole=standardMeasurementRole(e);
    const ref = e.modelRef, slotId = ref?.slotId || (standardRole ? e.bindingSlot.key : undefined);
    const issue = (code,message,severity = 'error') => report(code,severity,message,e.id,slotId);
    if (standardRole) {
      const slot=device.slots.find(item=>item.slotId===slotId);
      if (!slot) issue('missingSlot','标准成图引用的设备槽已移除，请核对 '+slotId);
      else if (e.bindingSlot.unit!==slot.unit || (standardRole==='position' ?
        !slot.allowedPointTypes.some(type=>discrete.has(type)) : !slot.allowedPointTypes.includes('analog')))
        issue('slotMismatch','标准成图显示项与设备槽的类型或单位不一致');
      if (!e.binding) issue('unboundValue','标准成图显示项尚未绑定','warning');
      else if (e.binding.property!==e.bindingSlot.property || e.binding.unit!==e.bindingSlot.unit)
        issue('slotMismatch','标准成图的显示类型或单位与已确认槽不一致');
    }
    if (ref) {
      const key = ref.role + '/' + (slotId || '');
      if (seen.has(key)) {
        issue('duplicateRole','同一设备出现重复的模型图元，请核对复制或分组结果');
        if (ref.role === 'slotValue') duplicates.add(slotId);
      }
      seen.add(key);
      if (slotId && !definitions.has(slotId) && !removed.has(slotId)) {
        removed.add(slotId);
        issue('missingSlot','设备已移除点位槽 ' + slotId + '，图元仍引用该槽');
      }
      if (ref.role === 'slotValue') {
        values.set(slotId,e);
        if (!e.binding && expected.has(slotId)) issue('unboundValue','设备槽已有点位，画面读数尚未绑定','warning');
      }
    }
    for (const binding of [e.binding,...Object.values(e.statusBindings || {})]) {
      if (!binding) continue;
      const {pointId,nodeId,unit,property} = binding;
      // Auxiliary states have their own slots, even on a bound primary switch.
      const scopedSlot=standardRole && binding!==e.binding ? undefined : slotId;
      const ownerMatches = scopedSlot ? expected.get(scopedSlot) === pointId : owned.has(pointId);
      if (scopedSlot && definitions.has(scopedSlot) && !ownerMatches)
        issue('slotMismatch','图元绑定与设备槽 ' + slotId + ' 的当前点位不一致');
      else if (!scopedSlot && !ownerMatches)
        issue('foreignPoint','关联设备的槽未引用该点');
      const point = points.get(pointId);
      if (!point) {
        issue('unavailableBinding','图元绑定点不存在或无权读取');
        continue;
      }
      if (!point.nodes.includes(nodeId)) issue('invalidSource','图元绑定的节点已不在该点来源中');
      if (property === 'state' ? !discrete.has(point.type) : collector && !measurements.has(point.type))
        issue('bindingType','图元显示方式与绑定点类型不匹配');
      if (property === 'value' && unit && unit !== point.unit)
        issue('bindingUnit','图元显示单位与逻辑点单位不一致','warning');
    }
  }
  return {values,duplicates,expected};
}

function resolveSource(point,value,nodeChoices,issue) {
  const {pointId,nodes} = point;
  if (!nodes.length) {
    issue('noSource','未配置采集来源');
    return;
  }
  // A global choice disambiguates new slots, never rewrites a specific valid
  // binding. In particular, two slots may intentionally use different nodes.
  const previous = value?.binding;
  if (previous?.pointId === pointId && nodes.includes(previous.nodeId)) return previous.nodeId;
  if (nodeChoices.has(pointId)) {
    const choice = nodeChoices.get(pointId);
    if (nodes.includes(choice)) return choice;
    issue('invalidChoice','所选节点已不在该点来源中');
    return;
  }
  if (nodes.length === 1) return nodes[0];
  issue('multipleSources','有多个采集来源，请指定节点','warning');
}

// Shared point references can suggest a manual association. Even a single
// match does not establish the primary owner or justify assigning equipment.
function unlinkedElements(scene,directory,issues) {
  if (scene.collector) return;
  const candidates = new Map();
  for (const d of directory.equipment) for (const b of d.pointBindings) {
    if (!candidates.has(b.pointId)) candidates.set(b.pointId,new Set());
    candidates.get(b.pointId).add(d);
  }
  for (const e of scene.elements) {
    if (e.equipmentId || e.panel) continue;
    const refs = elementReferences([e]);
    if (!refs.length) continue;
    const matches = [...(candidates.get(refs[0].pointId) || [])].filter(d =>
      refs.every(r => candidates.get(r.pointId)?.has(d)));
    const hint = matches.length === 1 ? '可核对设备“'+matches[0].name+'”' :
      matches.length ? '多个设备引用这些点，请人工核对' : '未找到共同引用这些点的设备';
    issues.push({code:'unlinked',severity:'info',equipmentId:'',elementId:e.id,
      message:'图元已绑点但尚未关联设备。'+hint+'。'});
  }
}

export function auditEquipment(scene,directory,points,selectedIds,nodeChoices = new Map()) {
  if (!scene.projectId || scene.projectId !== directory.projectId) throw new Error('画面和设备目录不属于同一工程。');
  const issues = [], slots = new Map();
  const byDevice = equipmentMembers(scene,issue => issues.push(issue));
  unlinkedElements(scene,directory,issues);
  issues.push(...primaryIssues(scene,directory));
  const devices = new Map(directory.equipment.map(d => [d.equipmentId,d]));
  for (const equipmentId of new Set([...byDevice.keys(),...selectedIds])) {
    const device = devices.get(equipmentId), members = byDevice.get(equipmentId) || [];
    const report = (code,severity,message,elementId = members[0]?.id,slotId) =>
      issues.push({code,severity,equipmentId,message,...(elementId && {elementId}),...(slotId && {slotId})});
    if (!device) {
      report('missingDevice','error','当前工程修订中找不到该设备');
      continue;
    }
    if (!members.length) report('notDrawn','info','所选设备尚未成图');
    if (device.configurationStatus === 'pending') report('pending','warning','设备组态尚未完成');
    if (!device.slots.length) report('noSlots','info','设备未定义点位槽');
    const {values,duplicates,expected} = inspectElements(members,device,points,!!scene.collector,report);
    const manual = members.length && !members.some(e => e.modelRef);
    const resolved = new Map();
    slots.set(equipmentId,resolved);
    for (const slot of device.slots) {
      const {slotId,name,required,allowedPointTypes,unit} = slot;
      const value = values.get(slotId), pointId = expected.get(slotId);
      const issue = (code,message,severity = 'error') =>
        report(code,severity,name + ' · ' + message,value?.id,slotId);
      resolved.set(slotId,{});
      if (!pointId) {
        if (required) issue('requiredSlot','必填槽尚未绑定');
        else issue('optionalSlot','可选槽尚未绑定','info');
        continue;
      }
      const point = points.get(pointId);
      if (!point) {
        // Unselected devices are audited against their existing scene bindings.
        // Their additional model points were not necessarily requested.
        if (selectedIds.has(equipmentId)) issue('unavailablePoint','逻辑点不存在或无权读取');
        continue;
      }
      const badType = !allowedPointTypes.includes(point.type), badUnit = unit && unit !== point.unit;
      if (badType) issue('slotType','逻辑点类型与槽定义不符');
      if (badUnit) issue('slotUnit','槽单位为 ' + unit + '，点单位为 ' + (point.unit || '未设置'));
      if (badType || badUnit || duplicates.has(slotId)) continue;
      // A manual drawing or collector group can intentionally display several
      // sources of the same point. Check those bindings, do not offer a remap.
      if (manual && point.nodes.length > 1) continue;
      const nodeId = resolveSource(point,value,nodeChoices,issue);
      if (nodeId) resolved.set(slotId,{point,nodeId});
    }
  }
  return {issues,slots};
}
