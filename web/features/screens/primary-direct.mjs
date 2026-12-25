import {pinCount} from '../equipment/primary-wiring.mjs';
import {validateScene} from './model.mjs';
import {editorLayers} from './drawing-layers.mjs';
import {splitWire} from './wire-operations.mjs';
import {standardMeasurementRole} from './standard-markers.mjs';

// Reuse editor splitting so bends, style, layer, group and outside anchors
// survive. Try a few alternate sites if a crossing blocks the centre.
function insertJunction(scene,wire) {
  const spans = wire.points.slice(1).map((p,segment) => {
    const q = wire.points[segment];
    return {segment,length:Math.hypot(p.x-q.x,p.y-q.y)};
  }).sort((a,b) => b.length-a.length);
  const positions = spans.filter(s => s.length>=16).slice(0,4).map(s => [s.segment,.5]);
  if (spans[0].length>=32) positions.push([spans[0].segment,.25],[spans[0].segment,.75]);
  if (wire.points.length>2) positions.push([Math.floor((wire.points.length-1)/2),0]);
  let failure;
  for (const [segment,ratio] of positions) {
    try {return splitWire(scene,wire.id,{segment,ratio,kind:'junction'});}
    catch (error) {
      if (!['DEVICE_CONFLICT','DEVICE_OUTSIDE','SEGMENT_SHORT'].includes(error.code)) throw error;
      failure ||= error;
    }
  }
  throw failure || new Error('线段过短，请手工调整布线后再添加连接点。');
}

function markNode(result,wireId,voltageV,cache) {
  const {scene,deviceId,wireIds:[,added]} = result;
  function stable(role,fresh) {
    const key = 'direct/'+wireId+'/'+role;
    if (!cache.has(key)) cache.set(key,fresh);
    return cache.get(key);
  }
  const nodeId = stable('node',deviceId), leadId = stable('lead',added);
  const elements = scene.elements.map(e => {
    if (e.id === deviceId) return {...e,id:nodeId,electrical:{role:'node',terminal:1,voltageV}};
    if (e.id === added) return {...e,id:leadId,startAnchor:{elementId:nodeId,terminal:1}};
    if (e.id === wireId) return {...e,endAnchor:{elementId:nodeId,terminal:1}};
    return e;
  });
  return {scene:{...scene,elements},nodeId};
}

// Direct device-to-device lines have no explicit connection node in the drawing.
// Only the selected wires, with a supplied nominal voltage, may acquire one.
export function prepareDirect(scene,directory,stationId,options={}) {
  const {direct=new Map(),equipment=new Map(),idCache=new Map()} = options;
  const candidates = [], issues = [], nodes = new Map(), pending = new Set(direct.keys());
  const reject = (elementId,message) => issues.push({elementId,message,blocking:true});
  const devices = new Map(directory.equipment.filter(e => e.stationId===stationId).map(e => [e.equipmentId,e]));
  const elements = new Map(scene.elements.map(e => [e.id,e]));
  const reserved = new Set(scene.elements.filter(e => e.componentRef || e.modelRef).map(e => e.groupId).filter(Boolean));
  if (scene.navigation) reserved.add(scene.navigation.groupId);
  const excluded = e => !e || e.panel || e.componentRef || e.modelRef || reserved.has(e.groupId) ||
    e.bindingSlot && standardMeasurementRole(e)!=='position';
  const dependencies = new Set();
  for (const e of scene.elements) for (const rule of e.displayRules || [])
    for (const c of rule.conditions) if (c.elementId) dependencies.add(c.elementId);
  function endpoint(anchor) {
    const item = elements.get(anchor?.elementId);
    if (excluded(item) || item.equipmentId && !devices.has(item.equipmentId) ||
        !Number.isInteger(anchor.terminal) || anchor.terminal<1 || anchor.terminal>pinCount(item.kind)) return;
    const id = !item.primaryRef && equipment.has(item.id) ? equipment.get(item.id) : item.equipmentId;
    const device = devices.get(id);
    if (device) return {id,label:device.name+' T'+anchor.terminal};
  }
  let next = scene;
  const protectedIds = direct.size ? editorLayers(scene).protectedIds : null;
  if (!scene.collector && directory.projectId === scene.projectId) for (const wire of scene.elements) {
    if (wire.kind !== 'wire' || excluded(wire) || wire.primaryRef || wire.rotation || wire.text ||
        dependencies.has(wire.id) || wire.equipmentId || wire.displayRules || wire.binding ||
        wire.statusBindings || wire.linkScreenId) continue;
    const a = endpoint(wire.startAnchor), b = endpoint(wire.endAnchor);
    if (!a || !b || a.id === b.id) continue;
    const title = a.label+' ↔ '+b.label;
    candidates.push({elementId:wire.id,title});
    if (!pending.delete(wire.id)) continue;
    const {voltageV,name='连接点 '+candidates.length} = direct.get(wire.id) || {};
    if (!Number.isInteger(voltageV) || voltageV<1 || voltageV>2000000) {
      reject(wire.id,title+' 的连接点需要 1～2000000 V 的整数电压。');
      continue;
    }
    if (typeof name!=='string' || !name.trim() || name.length>128 || /[\p{Cc}\p{Cs}]/u.test(name)) {
      reject(wire.id,title+' 的连接点名称须为 1～128 个有效字符。');
      continue;
    }
    if ([wire.id,wire.startAnchor.elementId,wire.endAnchor.elementId].some(id => protectedIds.has(id))) {
      reject(wire.id,title+' 的设备或连线位于隐藏或锁定层，请先显示并解锁。');
      continue;
    }
    try {
      const part = markNode(insertJunction(next,wire),wire.id,voltageV,idCache);
      next = part.scene;
      nodes.set(part.nodeId,{name,voltageV});
    } catch (error) {reject(wire.id,title+' · '+error.message);}
  }
  for (const id of pending) reject(id,'已选直连线不再满足拆分条件，请核对两端设备及接线。');
  if (nodes.size) {
    const error = validateScene(next)[0];
    if (error) {
      reject(nodes.keys().next().value,error);
      nodes.clear();
      next = scene;
    }
  }
  return {scene:next,candidates,nodes,issues};
}
