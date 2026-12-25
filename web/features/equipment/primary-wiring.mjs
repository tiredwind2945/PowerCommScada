import {validId,newStableId} from './model.mjs';

// Only primary terminals are included. The secondary pins of instrument
// transformers remain available for instrumentation on the drawing.
export const primaryKinds = Object.freeze({
  breaker:'断路器',disconnector:'隔离开关',loadSwitch:'负荷开关',fuse:'熔断器',
  transformer:'双绕组变压器',threeWindingTransformer:'三绕组变压器',
  currentTransformer:'电流互感器',voltageTransformer:'电压互感器',
  capacitor:'电容器',reactor:'电抗器',surgeArrester:'避雷器',
  earthingSwitch:'接地开关',ground:'接地',motor:'电动机',generator:'发电机',feederLine:'馈线'
});
const windings = new Set(['transformer','threeWindingTransformer']);
const single = new Set(['earthingSwitch','ground','motor','generator','voltageTransformer']);
export const pinCount = kind => single.has(kind) ? 1 : kind === 'threeWindingTransformer' ? 3 :
  typeof kind === 'string' && Object.hasOwn(primaryKinds,kind) ? 2 : 0;
export const emptyWiring = () => ({schemaVersion:1,nodes:[],devices:[]});
export function makePrimaryDevice(equipmentId,kind,prior) {
  if (!pinCount(kind)) throw new Error('请选择一次设备类型。');
  const names = windings.has(kind) ? kind === 'transformer' ? ['高压侧','低压侧'] : ['高压侧','中压侧','低压侧'] : [];
  const terminals = Array.from({length:pinCount(kind)},(_,i) => {
    const number = i+1;
    const saved = prior?.terminals.find(t => t.number === number);
    return saved || {terminalId:newStableId('terminal'),number,name:names[i] || '端子 '+number,nodeId:''};
  });
  return {equipmentId,kind,terminals};
}
export function stationWiring(directory,stationId) {
  const wiring = directory.primaryWiring || emptyWiring();
  const ids = new Set(directory.equipment.filter(e => e.stationId === stationId).map(e => e.equipmentId));
  return {schemaVersion:1,nodes:wiring.nodes.filter(n => n.stationId === stationId),
    devices:wiring.devices.filter(d => ids.has(d.equipmentId))};
}

const exact = (v,keys,optional) => v && typeof v === 'object' && !Array.isArray(v) &&
  Object.keys(v).length === keys.length + (optional && Object.hasOwn(v,optional) ? 1 : 0) &&
  keys.every(k => Object.hasOwn(v,k));
const name = v => typeof v === 'string' && !!v.trim() && v.length <= 128 && !/[\p{Cc}\p{Cs}]/u.test(v);
const bounded = (v,max,min=0) => Array.isArray(v) && v.length >= min && v.length <= max;
const templates = new Set(['single','sectioned','double','innerBridge','outerBridge']);
const bayKinds = new Set(['bus','incoming','feeder','tie','bridge','transformer','pt','earth']);
const slotRoles = new Set(['position','current','power','reactive','voltage']);

function schemeErrors(w,stations,equipment,nodes) {
  if (!Object.hasOwn(w,'schemes')) return [];
  if (!bounded(w.schemes,64)) return ['一次接线方案须为数组，最多 64 个。'];
  const instances = new Set(), available = new Map(w.devices.map(d => [d.equipmentId,d]));
  for (const scheme of w.schemes) {
    if (!exact(scheme,['schemaVersion','instanceId','stationId','templateId','version','name','bays']) ||
        scheme.schemaVersion!==1 || !validId(scheme.instanceId) || instances.has(scheme.instanceId) ||
        !stations.has(scheme.stationId) || !templates.has(scheme.templateId) ||
        !name(scheme.name) || !bounded(scheme.bays,256,1))
      return ['一次接线方案标识、站点、模板、名称或间隔数量无效。'];
    instances.add(scheme.instanceId);
    const bayIds = new Set(), ownedNodes = new Set();
    let version = 0;
    for (const b of scheme.bays) {
      if (!exact(b,['bayId','kind','version','name','section','spares','nodes','devices']) ||
          !validId(b.bayId) || bayIds.has(b.bayId) || !bayKinds.has(b.kind) || !name(b.name) ||
          ![1,2].includes(b.version) || ![0,1].includes(b.section) ||
          !Number.isInteger(b.spares) || b.spares<0 || b.spares>51 || !bounded(b.nodes,12) || !bounded(b.devices,12))
        return [scheme.name+' 的间隔标识、类型、名称、版本、分段或容量无效。'];
      bayIds.add(b.bayId);
      version = Math.max(version,b.version);
      const roles = new Set();
      for (const n of b.nodes) {
        if (!exact(n,['role','nodeId']) || !validId(n.role) || roles.has(n.role) || ownedNodes.has(n.nodeId) ||
            nodes.get(n.nodeId)?.stationId!==scheme.stationId)
          return [b.name+' 的方案节点或角色无效、重复或跨站。'];
        roles.add(n.role);
        ownedNodes.add(n.nodeId);
      }
    }
    if (version!==scheme.version) return [scheme.name+' 的方案版本必须与最高间隔版本一致。'];
    for (const b of scheme.bays) {
      const roles = new Set();
      for (const d of b.devices) {
        if (!exact(d,['role','equipmentId','terminals'],'slots') || !validId(d.role) || roles.has(d.role) ||
            !available.has(d.equipmentId) || equipment.get(d.equipmentId)?.stationId!==scheme.stationId)
          return [b.name+' 的一次设备或角色无效、重复或跨站。'];
        roles.add(d.role);
        // The snapshot records the previous connections for the upgrade preview.
        const pins = new Set(available.get(d.equipmentId).terminals.map(t => t.terminalId)), targets = new Set();
        available.delete(d.equipmentId);
        if (!bounded(d.terminals,pins.size,pins.size)) return [b.name+' 的方案端子数量与一次设备不符。'];
        for (const t of d.terminals) {
          if (!exact(t,['terminalId','nodeId']) || !pins.delete(t.terminalId) ||
              !ownedNodes.has(t.nodeId) || targets.has(t.nodeId))
            return [b.name+' 的方案端子缺失、重复，或目标不是方案内的不同节点。'];
          targets.add(t.nodeId);
        }
        if (!Object.hasOwn(d,'slots')) continue;
        if (!bounded(d.slots,5)) return [b.name+' 的方案设备最多引用 5 个量测槽。'];
        const slots = equipment.get(d.equipmentId).slots;
        const ids = new Set(Array.isArray(slots) ? slots.map(s=>s?.slotId) : []), used = new Set();
        for (const s of d.slots) {
          if (!exact(s,['role','slotId']) || !slotRoles.has(s.role) || used.has(s.role) ||
              !validId(s.slotId) || !ids.delete(s.slotId)) return [b.name+' 的量测角色或设备槽无效、重复。'];
          used.add(s.role);
        }
      }
    }
  }
  return [];
}

export function primaryWiringErrors(directory) {
  if (!Object.hasOwn(directory,'primaryWiring')) return [];
  const w = directory.primaryWiring;
  if (!exact(w,['schemaVersion','nodes','devices'],'schemes') || w.schemaVersion !== 1 ||
      ![w.nodes,w.devices].every(a => Array.isArray(a) && a.length <= 512))
    return ['一次接线模型需要 v1 结构，节点和设备各最多 512 项。'];
  const stations = new Set(directory.stations.map(s => s.stationId));
  const equipment = new Map(directory.equipment.map(d => [d.equipmentId,d]));
  const nodes = new Map(), ids = new Set(), errors = [];
  for (const n of w.nodes) {
    if (!exact(n,['nodeId','stationId','name','kind','voltageV']) || !validId(n.nodeId) ||
        !stations.has(n.stationId) || !['busbar','junction'].includes(n.kind) || nodes.has(n.nodeId))
      return ['一次接线节点标识重复、类型不受支持或站点不存在。'];
    if (!name(n.name)) errors.push('连接节点名称须为 1～128 个字符。');
    if (!Number.isInteger(n.voltageV) || n.voltageV<1 || n.voltageV>2000000)
      errors.push(n.name+' 的额定电压须为 1～2000000 V 的整数。');
    nodes.set(n.nodeId,n);
  }
  for (const d of w.devices) {
    if (!exact(d,['equipmentId','kind','terminals']) || ids.has(d.equipmentId) || !equipment.has(d.equipmentId))
      return ['一次设备不存在或重复。请核对设备目录及设备标识。'];
    const eq = equipment.get(d.equipmentId), count = pinCount(d.kind);
    if (!count || !Array.isArray(d.terminals) || d.terminals.length !== count)
      return [eq.name+' 的一次类型或端子数量不正确。'];
    ids.add(d.equipmentId);
    const terminals = new Set(), numbers = new Set(), connected = new Set(), volts = new Set();
    for (const t of d.terminals) {
      if (!exact(t,['terminalId','number','name','nodeId']) || !validId(t.terminalId) ||
          !Number.isInteger(t.number) || t.number<1 || t.number>count ||
          numbers.has(t.number) || terminals.has(t.terminalId))
        return [eq.name+' 的端子标识或编号无效、重复。'];
      if (!name(t.name)) errors.push(eq.name+' 的 T'+t.number+' 需要 1～128 个字符的端子名。');
      terminals.add(t.terminalId);
      numbers.add(t.number);
      if (t.nodeId === '') continue;
      const node = nodes.get(t.nodeId);
      if (!node || node.stationId !== eq.stationId) {
        errors.push(eq.name+' 的 T'+t.number+' 引用了其他站或缺失的节点。');
        continue;
      }
      if (connected.has(t.nodeId)) errors.push(eq.name+' 的不同端子不能短接到同一个节点。');
      connected.add(t.nodeId);
      volts.add(node.voltageV);
    }
    if (!windings.has(d.kind) && volts.size > 1) errors.push(eq.name+' 两端电压不同，请核对节点或变压器类型。');
  }
  return errors.concat(schemeErrors(w,stations,equipment,nodes));
}
