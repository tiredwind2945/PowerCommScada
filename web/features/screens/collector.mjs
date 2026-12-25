// Collector metadata contains presentation references only. All point bindings
// remain ordinary scene elements so authorization and package rewriting stay shared.
export const COLLECTOR_OVERVIEW_POINTS = 256;
export const COLLECTOR_DETAIL_POINTS = 32;
export const ORDINARY_SCREEN_POINTS = 256;
export const screenPointLimit = scene => scene.collector ? 1280 : ORDINARY_SCREEN_POINTS;
const id = value => typeof value === 'string' && /^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$/.test(value);
const text = (value, max, empty = false) => typeof value === 'string' && value.length <= max && (empty || !!value.trim());
const object = value => value && typeof value === 'object' && !Array.isArray(value);
const exact = (value, keys) => object(value) && Object.keys(value).length === keys.length && keys.every(key => Object.hasOwn(value, key));
export const collectorDetailIds = scene => new Set(scene.collector?.devices?.flatMap(device => device.detailElementIds || []) || []);
export function elementReferences(elements) {
  const refs = new Map();
  for (const element of elements) for (const binding of [element.binding, ...Object.values(element.statusBindings || {})])
    if (binding) refs.set(JSON.stringify([binding.nodeId, binding.pointId]), {nodeId: binding.nodeId, pointId: binding.pointId});
  return [...refs.values()];
}
export function collectorElements(scene, deviceKey = '') {
  const hidden = collectorDetailIds(scene);
  const detail = new Set(scene.collector?.devices.find(device => device.key === deviceKey)?.detailElementIds || []);
  return scene.elements.filter(element => !hidden.has(element.id) || detail.has(element.id));
}
export function validateCollector(scene) {
  if (!Object.hasOwn(scene, 'collector')) return [];
  const c = scene.collector, errors = [];
  if (!object(c)||!exact(Object.fromEntries(Object.entries(c).filter(([key])=>key!=='generation')), ['schemaVersion','stationName','source','devices','requiredElementIds']) || c.schemaVersion !== 1
    || !text(c.stationName, 96) || !['sample','configured'].includes(c.source)
    || !Array.isArray(c.devices) || !c.devices.length || c.devices.length > 32
    || !Array.isArray(c.requiredElementIds) || c.requiredElementIds.length > 1280) return ['集电线路元数据格式或预算无效'];
  const elements = new Map((scene.elements || []).map(element => [element.id, element]));
  const keys = new Set(), groups = new Set(), anchors = new Set(), details = new Set();
  for (const d of c.devices) {
    if (!exact(d, ['key','code','line','branchBox','groupId','anchorId','detailElementIds']) || !id(d.key)
      || !text(d.code,32) || !text(d.line,64) || !text(d.branchBox,64,true) || !id(d.groupId) || !id(d.anchorId)
      || !Array.isArray(d.detailElementIds) || d.detailElementIds.length > 32) {errors.push('设备导航格式无效'); continue;}
    const anchor = elements.get(d.anchorId);
    if (keys.has(d.key) || groups.has(d.groupId) || anchors.has(d.anchorId) || !anchor || anchor.groupId !== d.groupId)
      errors.push('设备身份、分组或定位图元重复/不存在');
    keys.add(d.key); groups.add(d.groupId); anchors.add(d.anchorId);
    for (const ref of d.detailElementIds) {
      const e = elements.get(ref);
      if (!id(ref) || details.has(ref) || !e || e.groupId !== d.groupId || !['value','text'].includes(e.kind)
        || ref === d.anchorId || e.linkScreenId) errors.push('详情必须引用同设备组的独立数值或文字图元');
      details.add(ref);
    }
    if (elementReferences(d.detailElementIds.map(ref => elements.get(ref)).filter(Boolean)).length > 32)
      errors.push('设备详情超过32点');
  }
  if(Object.hasOwn(c,'generation')){
    const g=c.generation,roles=['isolator','lv1','lv2','out1','out2','voltage','current','activePower','reactivePower'];
    if(!exact(g,['schemaVersion','templateVersion','rows'])||g.schemaVersion!==1||g.templateVersion!==1||!Array.isArray(g.rows)||g.rows.length!==keys.size
      ||new Set(g.rows.map(r=>r?.key)).size!==keys.size||g.rows.some(r=>!exact(r,['key','variant','notApplicable'])||!keys.has(r.key)||!['single','dual'].includes(r.variant)||!Array.isArray(r.notApplicable)||r.notApplicable.length>9||new Set(r.notApplicable).size!==r.notApplicable.length||r.notApplicable.some(role=>!roles.includes(role))))errors.push('生成来源或不适用槽记录无效');
  }
  if (new Set(c.requiredElementIds).size !== c.requiredElementIds.length
    || c.requiredElementIds.some(ref => !id(ref) || !elements.has(ref) || !elements.get(ref).bindingSlot)) errors.push('必需绑定槽引用无效');
  if (elementReferences((scene.elements || []).filter(e => !details.has(e.id))).length > 256) errors.push('总览超过256点');
  return errors;
}
export function collectorReadiness(scene,{serverChecksMappings=false}={}) {
  if (!scene.collector) return [];
  const errors = [], elements = new Map(scene.elements.map(e => [e.id,e]));
  if (scene.collector.source === 'sample') errors.push('隔离样板不能发布为现场画面');
  for (const device of scene.collector.devices) if (!elements.get(device.anchorId)?.equipmentId) errors.push(`${device.code}：尚未关联真实设备`);
  if (serverChecksMappings) return errors;
  for (const ref of scene.collector.requiredElementIds) {
    const e = elements.get(ref);
    if (e?.binding?.property === 'state' && !e.binding.states.some(s => s.meaning === 'open')
      || e?.binding?.property === 'state' && !e.binding.states.some(s => s.meaning === 'closed')) errors.push(`${e.bindingSlot?.label || ref}：需明确分/合映射`);
  }
  return errors;
}

export function validCollectorNavigation(value) {
  return exact(value,['schemaVersion','stationName','devices'])&&value.schemaVersion===1&&text(value.stationName,96)
    &&Array.isArray(value.devices)&&value.devices.length>0&&value.devices.length<=32
    &&new Set(value.devices.map(d=>d?.key)).size===value.devices.length
    &&value.devices.every(d=>exact(d,['key','code','line','branchBox'])&&id(d.key)&&text(d.code,32)&&text(d.line,64)&&text(d.branchBox,64,true));
}
export function collectorNavigationEntries(page,scene) {
  const current=scene.collector.devices.map(d=>({...d,screenId:scene.screenId,stationName:scene.collector.stationName}));
  const others=(page?.screens||[]).filter(s=>s.screenId!==scene.screenId&&validCollectorNavigation(s.collectorNavigation))
    .flatMap(s=>s.collectorNavigation.devices.map(d=>({...d,screenId:s.screenId,stationName:s.collectorNavigation.stationName})));
  return [...current,...others];
}
