import {pinCount} from '../equipment/primary-wiring.mjs';
import {validId} from '../equipment/model.mjs';
import {nearestDrawiconTerminal} from './drawicon-geometry.mjs';
import {anchorPosition,reshapeWire,sameWireAnchor} from './wire-anchors.mjs';
import {editorLayers} from './drawing-layers.mjs';

const own = (obj,k) => Object.hasOwn(obj,k);
const roles = ['device','deviceLabel','node','nodeLabel','lead'];
export const primaryKey = ({equipmentId,primaryRef:r}) => JSON.stringify(
  [r.role,equipmentId || r.nodeId,r.terminalId || '']);

export function validatePrimaryReferences(scene,error) {
  if (!Array.isArray(scene.elements) || scene.elements.length>2000) return;
  const seen = new Set(), pins = new Set(), byId = new Map(scene.elements.map(e => [e?.id,e]));
  scene.elements.forEach((e,index) => {
    if (!e || !own(e,'primaryRef')) return;
    const r = e.primaryRef;
    const fail = message => error('elements['+index+'].primaryRef',message);
    if (scene.collector || scene.navigation && scene.navigation.groupId === e.groupId ||
        ['panel','componentRef','modelRef'].some(k => own(e,k)))
      return fail('一次接线标记仅适用于普通画面的独立图元。');
    if (!r || r.schemaVersion !== 1 || !roles.includes(r.role)) return fail('一次接线标记版本或角色无效。');
    const lead = r.role === 'lead', node = r.role === 'node' || r.role === 'nodeLabel';
    const label = r.role.endsWith('Label');
    if (node === own(e,'equipmentId') || !node && !validId(e.equipmentId) ||
        Object.keys(r).length !== 2+Number(node || lead)+Number(lead)+Number(label) ||
        (node || lead) && !validId(r.nodeId) || lead && !validId(r.terminalId) ||
        label && (typeof r.baseText !== 'string' || !r.baseText.trim() || r.baseText.length>128))
      return fail('一次设备、节点、端子或标签字段不完整。');
    if (label && e.kind !== 'text' || r.role === 'device' && !pinCount(e.kind) ||
        r.role === 'node' && (!['busbar','junction'].includes(e.kind) || !e.electrical))
      return fail('一次图元的种类或电气属性不符。');
    const key = primaryKey(e);
    if (seen.has(key)) return fail('一次设备、节点、标签或端子引线重复。');
    seen.add(key);
    if (!lead) return;
    const pin = e.equipmentId+'/'+e.startAnchor?.terminal;
    if (pins.has(pin)) return fail('同一设备端子不能生成多条引线。');
    pins.add(pin);
    const device = byId.get(e.startAnchor?.elementId), target = byId.get(e.endAnchor?.elementId);
    if (e.kind !== 'wire' || device?.primaryRef?.role !== 'device' || device.equipmentId !== e.equipmentId ||
        !Number.isInteger(e.startAnchor?.terminal) || e.startAnchor.terminal<1 || e.startAnchor.terminal>pinCount(device.kind) ||
        target?.primaryRef?.role !== 'node' || target.primaryRef.nodeId !== r.nodeId ||
        (target.kind === 'busbar' ? !Number.isFinite(e.endAnchor?.busRatio) : e.endAnchor?.terminal !== 1))
      fail('引线必须从一次设备的对应端子接至指定节点。请在一次接线模型中改接。');
  });
}

// Construction can legitimately add/remove members. Ordinary edits may move
// equipment and bend wires, but must not silently retarget managed terminals.
export function primaryEditError(before,after) {
  if (!before.elements.some(e => e.primaryRef)) return '';
  const old = new Map(before.elements.map(e => [e.id,e]));
  for (const e of after.elements) {
    const prior = old.get(e.id);
    if (!prior?.primaryRef) continue;
    if (!e.primaryRef || primaryKey(prior) !== primaryKey(e) || prior.kind !== e.kind ||
        prior.primaryRef.role === 'node' && prior.electrical?.voltageV !== e.electrical?.voltageV ||
        prior.primaryRef.role === 'lead' && (prior.primaryRef.nodeId !== e.primaryRef.nodeId ||
          prior.startAnchor.elementId !== e.startAnchor?.elementId ||
          prior.startAnchor.terminal !== e.startAnchor?.terminal || prior.endAnchor.elementId !== e.endAnchor?.elementId))
      return '一次接线图的设备类型、节点电压和端子归属请在“一次接线模型”中修改。';
  }
  return '';
}

// The drawing can prove endpoint identity and some electrical constraints.
// Station membership and unmapped pins are checked against the directory at sync.
function leadContext(scene,wireId,layers) {
  const items = new Map(scene.elements.map(e => [e.id,e]));
  const wire = items.get(wireId);
  const device = items.get(wire?.startAnchor?.elementId);
  const current = items.get(wire?.endAnchor?.elementId);
  if (wire?.primaryRef?.role !== 'lead' || device?.primaryRef?.role !== 'device' ||
      device.equipmentId !== wire.equipmentId || current?.primaryRef?.role !== 'node' ||
      current.primaryRef.nodeId !== wire.primaryRef.nodeId)
    throw new Error('一次引线的设备或节点已变化，请重新核对。');
  const others = scene.elements.filter(e => e.primaryRef?.role === 'lead' &&
    e.equipmentId === wire.equipmentId && e.id !== wire.id).map(e => items.get(e.endAnchor.elementId));
  const transformer = ['transformer','threeWindingTransformer'].includes(device.kind);
  const reason = node => {
    if (node?.primaryRef?.role !== 'node' || !['busbar','junction'].includes(node.kind))
      return '一次引线终点只能接入一次模型中的母线或连接点。';
    if ([device,wire,current,node].some(e => layers.protectedIds.has(e.id))) return '请先显示并解锁相关图层。';
    if (others.includes(node)) return '同一设备的不同端子不能短接到同一节点。';
    if (!transformer && others.some(n => n?.electrical?.voltageV !== node.electrical?.voltageV))
      return '设备两端电压不同，请核对节点。';
    return '';
  };
  return {wire,items,device,reason};
}

export function primaryLeadTargets(scene,wireId,layers=editorLayers(scene)) {
  const {reason} = leadContext(scene,wireId,layers);
  const labels = new Map(scene.elements.filter(e => e.primaryRef?.role === 'nodeLabel' && !layers.hidden.has(e.id))
    .map(e => [e.primaryRef.nodeId,e.text]));
  return scene.elements.filter(e => e.primaryRef?.role === 'node' && !layers.hidden.has(e.id))
    .map(node => ({node,label:labels.get(node.primaryRef.nodeId) || node.primaryRef.nodeId,reason:reason(node)}));
}

// Construct the entire change from the original wire and the chosen destination.
// A drag supplies the exact tap. The inspector projects the pin onto the chosen bus.
export function retargetPrimaryLead(scene,wireId,destination,layers=editorLayers(scene)) {
  const {wire,items,device,reason} = leadContext(scene,wireId,layers);
  const choose = typeof destination === 'string';
  const node = items.get(choose ? destination : destination?.elementId);
  const blocked = reason(node);
  if (blocked) throw new Error(blocked);
  const start = anchorPosition(device,wire.startAnchor);
  let anchor = destination;
  if (choose) {
    if (wire.endAnchor.elementId === node.id) return scene;
    anchor = node.kind === 'busbar'
      ? {elementId:node.id,busRatio:nearestDrawiconTerminal({elements:[node]},start,Number.MAX_VALUE)?.busRatio}
      : {elementId:node.id,terminal:1};
  }
  const end = anchorPosition(node,anchor);
  if (!end || (node.kind === 'busbar' ? !Number.isFinite(anchor.busRatio) : anchor.terminal !== 1))
    throw new Error('一次引线终点位置无效。');
  if (sameWireAnchor(wire.endAnchor,anchor)) return scene;
  if (!start || Math.hypot(start.x-end.x,start.y-end.y) <= 1e-5) throw new Error('引线两端重合，请选择其他接点。');
  const next = reshapeWire({...wire,endAnchor:{...anchor},
    primaryRef:{...wire.primaryRef,nodeId:node.primaryRef.nodeId}},null,end);
  if (!next) throw new Error('一次引线跨度超过画布上限。');
  return {...scene,elements:scene.elements.map(e => e === wire ? next : e)};
}

// Compare against the authoritative directory, including primary nodes which
// have no equipmentId. Detached drawings are deliberately not auto-enrolled.
export function primaryIssues(scene,directory) {
  const elements = scene.elements.filter(e => e.primaryRef);
  if (!elements.length) return [];
  const wiring = directory.primaryWiring;
  const nodes = new Map(wiring?.nodes.map(n => [n.nodeId,n]));
  const devices = new Map(wiring?.devices.map(d => [d.equipmentId,d]));
  const represented = new Set(elements.filter(e => e.primaryRef.role === 'device').map(e => e.equipmentId));
  const leads = new Set(), issues = [];
  for (const e of elements) {
    const {role,nodeId,terminalId} = e.primaryRef;
    const d = devices.get(e.equipmentId), n = nodes.get(nodeId);
    const mismatch = message => issues.push({equipmentId:e.equipmentId || '',elementId:e.id,code:'primaryMismatch',
      severity:'error',message:message+'，请在“一次接线模型”中更新。'});
    if (role === 'node' || role === 'nodeLabel') {
      if (!n) mismatch('连接节点已移除');
      else if (role === 'node' && (e.electrical.voltageV !== n.voltageV || e.kind !== n.kind)) mismatch('节点类型或电压已变化');
    } else if (!d) mismatch('设备已移出一次接线模型');
    else if (role === 'device' && e.kind !== d.kind) mismatch('一次设备类型有变化');
    else if (role === 'lead') {
      leads.add(e.equipmentId+'/'+terminalId);
      const terminal = d.terminals.find(t => t.terminalId === terminalId);
      if (!n || !terminal || terminal.nodeId !== nodeId || terminal.number !== e.startAnchor.terminal)
        mismatch('T'+e.startAnchor.terminal+' 与当前模型的接线不符');
    }
  }
  for (const id of represented) {
    for (const t of devices.get(id)?.terminals || []) if (t.nodeId && !leads.has(id+'/'+t.terminalId)) {
      issues.push({code:'missingLead',severity:'warning',equipmentId:id,
        elementId:elements.find(e => e.equipmentId===id && e.primaryRef.role === 'device').id,
        message:'T'+t.number+' 已在模型接入节点，画面缺少引线。'});
    }
  }
  return issues;
}
