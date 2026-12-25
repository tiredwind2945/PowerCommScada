import {newStableId,validId} from '../equipment/model.mjs';
import {emptyWiring,makePrimaryDevice,pinCount,primaryKinds} from '../equipment/primary-wiring.mjs';
import {validateWireAnchors} from './wire-anchors.mjs';
import {standardMeasurementRole} from './standard-markers.mjs';

const marker = (role,fields) => ({schemaVersion:1,role,...fields});
const isNode = e => e?.kind === 'busbar' || e?.kind === 'junction';
const index = (list,key) => new Map(list.map(item => [item[key],item]));

// Reserve the IDs on the drawing before matching unmarked pins by number.
// An old lead may still identify the same terminal after a catalogue renumber.
function terminalsOf(device,prior,stable,issue) {
  const {equipmentId,kind,links} = device;
  const previous = prior?.terminals || [];
  const claimed = new Set();
  const ids = new Map();
  for (const [number,{wire}] of links) {
    if (!wire.primaryRef) continue;
    const id = wire.primaryRef.terminalId;
    if (!validId(id) || claimed.has(id)) {
      issue(wire,'引线的端子标识无效或重复，请核对 '+equipmentId+' 的 T'+number+'。');
      continue;
    }
    const original = previous.find(t => t.terminalId === id);
    if (prior && original?.number !== number)
      issue(wire,equipmentId+' 的 T'+number+' 与模型端子标识或编号不一致，保留图上标识供比对。',false);
    claimed.add(id);
    ids.set(number,id);
  }
  const template = makePrimaryDevice(equipmentId,kind);
  for (const t of previous) {
    if (t.number <= template.terminals.length && !ids.has(t.number) && !claimed.has(t.terminalId)) {
      claimed.add(t.terminalId);
      ids.set(t.number,t.terminalId);
    }
  }
  const terminals = template.terminals.map(t => {
    const {number} = t;
    const displaced = previous.find(p => p.number <= template.terminals.length && !claimed.has(p.terminalId));
    const terminalId = ids.get(number) || displaced?.terminalId ||
      stable('terminal/'+equipmentId+'/'+number,() => t.terminalId,claimed);
    claimed.add(terminalId);
    const original = previous.find(p => p.terminalId === terminalId);
    return {terminalId,number,name:original?.name ?? t.name,nodeId:links.get(number)?.nodeId || ''};
  });
  // The transport does not prescribe terminal order. Retain it on a no-op.
  const order = previous.map(t => t.terminalId);
  return terminals.sort((a,b) => order.indexOf(a.terminalId)-order.indexOf(b.terminalId));
}

/**
 * Extract an explicit station view, without modifying the drawing or directory.
 * Empty pins describe only what is drawn. The caller reconciles this candidate
 * with the saved drawing and directory before deciding whether to disconnect.
 */
export function reversePrimary(scene,directory,stationId,options={}) {
  const wiring = directory.primaryWiring || emptyWiring();
  const result = {scene,wiring,devices:[],nodes:[],issues:[],adopted:[]};
  const issue = (element,message,blocking=true) => result.issues.push({elementId:element?.id || '',message,blocking});
  if (scene.collector || (directory.projectId && scene.projectId !== directory.projectId) ||
      !directory.stations.some(s => s.stationId === stationId)) {
    issue(null,'请在同一工程的普通画面中选择有效站点。');
    return result;
  }
  const elements = index(scene.elements,'id');
  if (elements.size !== scene.elements.length || scene.elements.some(e => !validId(e.id))) {
    issue(null,'画面图元标识无效或重复，无法唯一确定接线端点。');
    return result;
  }
  const reserved = new Set(scene.elements.filter(e => e.componentRef || e.modelRef).map(e => e.groupId).filter(Boolean));
  if (scene.navigation) reserved.add(scene.navigation.groupId);
  const eligible = e => !e.panel && !e.componentRef && !e.modelRef && !reserved.has(e.groupId) &&
    (!e.bindingSlot || standardMeasurementRole(e)==='position');
  const stable = (suffix,create,claimed) => {
    const key = stationId+'/'+suffix;
    const cached = options.idCache?.get(key);
    const value = cached && !claimed?.has(cached) ? cached : create();
    options.idCache?.set(key,value);
    return value;
  };
  const catalog = index(directory.equipment,'equipmentId');
  const modeled = index(wiring.devices,'equipmentId'), known = index(wiring.nodes,'nodeId');
  const devices = new Map(), assigned = new Set(), updates = new Map();
  const adopt = (e,changes) => {
    if (!e.primaryRef) result.adopted.push(e.id);
    updates.set(e.id,{...e,...changes});
  };

  for (const e of scene.elements) {
    if (!pinCount(e.kind) || !eligible(e)) continue;
    const mapped = !e.primaryRef && options.equipment?.has(e.id);
    const equipmentId = mapped ? options.equipment.get(e.id) : e.equipmentId;
    if (!equipmentId && !e.primaryRef) {
      if (!mapped) issue(e,primaryKinds[e.kind]+' 未关联目录设备，已跳过。',false);
      continue;
    }
    const eq = catalog.get(equipmentId);
    if (!eq || !validId(equipmentId) || e.primaryRef && e.primaryRef.role !== 'device') {
      issue(e,'设备引用无效，请核对图元与目录的关联。');
      continue;
    }
    if (eq.stationId !== stationId || mapped && e.equipmentId && catalog.get(e.equipmentId)?.stationId !== stationId) {
      if (mapped) issue(e,'不能将其他站点的设备映射到本站。');
      continue;
    }
    if (assigned.has(equipmentId)) {
      issue(e,eq.name+' 已被另一图元关联，请为每台一次设备只保留一个图元。');
      continue;
    }
    assigned.add(equipmentId);
    const item = {elementId:e.id,equipmentId,kind:e.kind};
    result.devices.push(item);
    devices.set(e.id,{...item,links:new Map()});
    adopt(e,{equipmentId,primaryRef:marker('device')});
  }

  const reached = new Set(), foreign = new Set(), bridges = [];
  for (const wire of scene.elements) {
    if (wire.kind !== 'wire') continue;
    const from = elements.get(wire.startAnchor?.elementId), to = elements.get(wire.endAnchor?.elementId);
    const reverse = devices.has(to?.id);
    const symbol = reverse ? to : from, target = reverse ? from : to;
    const device = devices.get(symbol?.id);
    if (!device) {
      if (isNode(target) && isNode(symbol)) bridges.push(wire);
      else if (isNode(target) || isNode(symbol)) {
        const other = isNode(target) ? symbol : target;
        const owner = catalog.get(other?.equipmentId);
        if (owner && owner.stationId !== stationId) foreign.add((isNode(target) ? target : symbol).id);
      }
      if (wire.primaryRef && assigned.has(wire.equipmentId)) issue(wire,'一次引线未指向所属设备，请核对端点。');
      continue;
    }
    const pin = reverse ? wire.endAnchor : wire.startAnchor;
    const endpoint = reverse ? wire.startAnchor : wire.endAnchor;
    const number = pin.terminal;
    const title = catalog.get(device.equipmentId).name+' · T'+number;
    if (!eligible(wire) || wire.equipmentId && wire.equipmentId !== device.equipmentId ||
        wire.primaryRef && wire.primaryRef.role !== 'lead') {
      issue(wire,title+' 的引线已被其他对象占用。');
      continue;
    }
    if (!Number.isInteger(number) || number < 1 || number > pinCount(symbol.kind)) {
      const secondary = ['currentTransformer','voltageTransformer'].includes(symbol.kind) && number>pinCount(symbol.kind);
      issue(wire,title+' 不属于设备的一次端子。',!secondary || !!wire.primaryRef);
      continue;
    }
    if (pinCount(target?.kind) || !isNode(target) && options.directWireIds?.has(wire.id)) {
      issue(wire,title+' 与设备直接相连，请先拆分直连线并指定连接点。');
      continue;
    }
    if (!isNode(target)) {
      issue(wire,title+' 未锚定到母线或连接点，不能据此判断接线。',!!wire.primaryRef ||
        !!modeled.get(device.equipmentId)?.terminals.find(t => t.number === number)?.nodeId);
      continue;
    }
    let invalid = false;
    validateWireAnchors([symbol,target,wire],() => {invalid = true;});
    if (invalid || (target.kind === 'busbar' ? !Number.isFinite(endpoint.busRatio) : endpoint.terminal !== 1)) {
      issue(wire,title+' 的引线端点位置或锚点无效。');
      continue;
    }
    if (device.links.has(number)) {
      issue(wire,title+' 接入多条引线，请使用独立连接点分支。');
      continue;
    }
    reached.add(target.id);
    device.links.set(number,{wire,pin,endpoint,reverse});
  }

  const byNode = new Map(), occupied = new Set();
  for (const e of scene.elements) {
    if (!isNode(e)) continue;
    const choice = options.nodes?.get(e.id);
    const id = e.primaryRef?.nodeId || choice?.nodeId;
    const prior = known.get(id);
    const requested = reached.has(e.id) || !!choice;
    if (!requested && !(e.primaryRef && (prior?.stationId === stationId || !prior && directory.stations.length === 1))) continue;
    if (prior && prior.stationId !== stationId || foreign.has(e.id)) {
      issue(e,'连接节点涉及其他站点，不能跨站建立一次接线。');
      continue;
    }
    if (!eligible(e) || e.equipmentId || e.linkScreenId && e.electrical?.role !== 'port') {
      issue(e,'该节点已关联设备、组件或画面跳转，请先核对用途。');
      continue;
    }
    if (e.primaryRef && (e.primaryRef.role !== 'node' || !validId(e.primaryRef.nodeId)) ||
        !e.primaryRef && choice?.nodeId && !prior) {
      issue(e,'连接节点标识无效或指定的模型节点已不存在。');
      continue;
    }
    const nodeId = id || stable('node/'+e.id,() => newStableId('node'));
    if (occupied.has(nodeId) || !id && known.has(nodeId)) {
      issue(e,'同一连接节点已被其他图元占用。');
      continue;
    }
    const bus = e.kind === 'busbar';
    const name = choice?.name ?? prior?.name ?? (e.text?.trim() || (bus ? '母线 ' : '连接点 ')+(byNode.size+1));
    const voltageV = e.electrical?.voltageV ?? choice?.voltageV ?? prior?.voltageV ?? 0;
    if (!Number.isInteger(voltageV) || voltageV<1 || voltageV>2000000)
      issue(e,name+' 缺少有效电压，请填写 1～2000000 V 的整数。');
    if (typeof name !== 'string' || !name.trim() || name.length>128 || /[\p{Cc}\p{Cs}]/u.test(name))
      issue(e,'节点名称须为 1～128 个有效字符。');
    const electrical = e.electrical || {role:'node',terminal:bus ? 0 : 1,voltageV};
    occupied.add(nodeId);
    byNode.set(e.id,nodeId);
    known.set(nodeId,{nodeId,kind:e.kind,stationId,name,voltageV});
    result.nodes.push({elementId:e.id,nodeId,kind:e.kind});
    adopt(e,{electrical,primaryRef:marker('node',{nodeId})});
  }

  for (const wire of bridges) if (byNode.has(wire.startAnchor.elementId) || byNode.has(wire.endAnchor.elementId))
    issue(wire,'两个节点间的手工线已保留，模型未合并节点。请核对是否需要用馈线设备连接。',false);

  for (const device of devices.values()) {
    const {equipmentId,elementId,kind,links} = device;
    for (const link of links.values()) link.nodeId = byNode.get(link.endpoint.elementId);
    const prior = modeled.get(equipmentId);
    if (!links.size && prior?.terminals.some(t => t.nodeId))
      issue(elements.get(elementId),catalog.get(equipmentId).name+' 在图中没有引线，请核对是否只展示局部接线。',false);
    const terminals = terminalsOf(device,prior,stable,issue);
    modeled.set(equipmentId,{equipmentId,kind,terminals});
    for (const {terminalId,number,nodeId} of terminals) {
      if (!nodeId) continue;
      const {wire,pin,endpoint,reverse} = links.get(number);
      adopt(wire,{equipmentId,primaryRef:marker('lead',{terminalId,nodeId}),
        startAnchor:pin,endAnchor:endpoint,points:reverse ? [...wire.points].reverse() : wire.points});
    }
  }
  result.scene = {...scene,elements:scene.elements.map(e => updates.get(e.id) || e)};
  result.wiring = {...wiring,nodes:[...known.values()],devices:[...modeled.values()]};
  return result;
}
