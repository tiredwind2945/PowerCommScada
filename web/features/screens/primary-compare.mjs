import {emptyWiring,primaryKinds} from '../equipment/primary-wiring.mjs';
import {semanticEqual} from './common-selection-value.mjs';
import {voltageLabel} from './electrical-model.mjs';

const index = (items,key) => new Map(items.map(item => [item[key],item]));
const endpoint = (device,pin) => device.terminals.find(t => t.number === pin);
const kindName = k => primaryKinds[k] || (k === 'busbar' ? '母线' : '连接点');
const signature = n => n && {kind:n.kind,voltageV:n.voltageV};
const nodeText = n => n ? kindName(n.kind)+' · '+voltageLabel(n.voltageV) : '无';
const baseline = (scene,role,key) => new Map((scene?.elements || []).filter(e => e.primaryRef?.role === role)
  .map(e => [key(e),e]));
const linkKey = (id,tid) => id+'/'+tid;

// A partial drawing does not establish that an absent lead was disconnected.
export function comparePrimary(saved,reverse,directory,stationId,options={}) {
  const model = directory.primaryWiring || emptyWiring();
  const inventory = index(directory.equipment.filter(d => d.stationId === stationId),'equipmentId');
  const nodes = index(model.nodes,'nodeId'), devices = index(model.devices,'equipmentId');
  const drawnNodes = index(reverse.wiring.nodes,'nodeId'), drawnDevices = index(reverse.wiring.devices,'equipmentId');
  const nodeIds = new Set(reverse.nodes.map(n => n.nodeId)), deviceIds = new Set(reverse.devices.map(d => d.equipmentId));
  const existing = new Set([...Array.from(nodeIds,id => 'n/'+id),...Array.from(deviceIds,id => 'd/'+id)]);
  const oldNodes = baseline(saved,'node',e => e.primaryRef.nodeId);
  const oldLabels = baseline(saved,'nodeLabel',e => e.primaryRef.nodeId);
  const labels = baseline(reverse.scene,'nodeLabel',e => e.primaryRef.nodeId);
  const oldDevices = baseline(saved,'device',e => e.equipmentId);
  const oldLeads = baseline(saved,'lead',e => linkKey(e.equipmentId,e.primaryRef.terminalId));
  const omit = new Set(), rows = [];
  const nodeName = (id,side) => {
    if (!id) return '未接线';
    const label = side==='before' ? oldLabels.get(id) : side==='local' ? labels.get(id) : null;
    return label?.text || (side==='before' ? id : (nodes.get(id) || drawnNodes.get(id))?.name || id);
  };
  const describe = (d,identity=false) => d ? kindName(d.kind)+' · '+d.terminals.map(t =>
    'T'+t.number+(identity ? ' ['+t.terminalId+']' : '')+' '+nodeName(t.nodeId)).join(' / ') : '无';
  const entityName = id => inventory.get(id)?.name || id;
  const missing = options.includeMissing;
  function decide(key,elementId,title,before,drawing,remote,status,suggested,choices=['drawing','model']) {
    const value = options.resolutions?.get(key);
    const choice = choices.includes(value) ? value : suggested;
    rows.push({key,elementId,title,before,drawing,remote,status,choice,choices,conflict:!suggested});
    return choice;
  }
  function compare(key,id,title,before,local,remote,show,missingLead=false) {
    if (semanticEqual(local,remote)) return 'same';
    const known = before !== undefined, fromDrawing = known && semanticEqual(before,remote);
    const fromModel = known && semanticEqual(before,local);
    if (!known && missingLead) return decide(key,id,title,'未展示',show(local),show(remote),'缺少引线',
      missing ? 'model' : 'keep',['keep','model','drawing']);
    const status = fromDrawing ? '图上变更' : fromModel ? '模型变更' : known ? '双方改动' : '无共同基准';
    const choice = decide(key,id,title,known?show(before,'before'):'—',show(local,'local'),show(remote),status,
      fromDrawing ? 'drawing' : fromModel ? 'model' : '');
    if (key.startsWith('pin/')) {
      const row = rows.at(-1);
      row.ids = {before,drawing:local,remote};
      if (row.drawing === row.remote) {
        row.drawing += ' ('+local+')';
        row.remote += ' ('+remote+')';
      }
    }
    return choice;
  }
  // Removing a symbol only affects this sheet until explicitly confirmed.
  function absent(id,was,previous,what,name,set,map,key,changed) {
    const choice = decide(key,was?.id || '',name,previous,'未上图',what,
      changed?'移除与修改冲突':was?'图上移除':'仅在模型',
      changed ? '' : missing ? 'model' : 'keep',was ? ['keep','model','drawing'] : ['keep','model']);
    if (choice === 'model') set.add(id);
    if (choice === 'drawing') {map.delete(id);set.add(id);}
  }
  for (const n of model.nodes) if (n.stationId===stationId && !nodeIds.has(n.nodeId)) {
    const old = oldNodes.get(n.nodeId);
    const prior = old && {kind:old.kind,voltageV:old.electrical.voltageV};
    absent(n.nodeId,old,nodeText(prior),nodeText(n),n.name,nodeIds,nodes,'node/'+n.nodeId,
      old && !semanticEqual(signature(n),prior));
  }
  const priorPins = new Map();
  for (const e of oldLeads.values()) {
    if (!priorPins.has(e.equipmentId)) priorPins.set(e.equipmentId,[]);
    priorPins.get(e.equipmentId).push({number:e.startAnchor.terminal,...e.primaryRef});
  }
  for (const d of model.devices) if (inventory.has(d.equipmentId) && !deviceIds.has(d.equipmentId)) {
    const id = d.equipmentId, old = oldDevices.get(id), pins = priorPins.get(id) || [];
    const changed = old && (old.kind!==d.kind || pins.some(t => {
      const current = endpoint(d,t.number);
      return current?.terminalId!==t.terminalId || current.nodeId!==t.nodeId;
    }));
    absent(id,old,old ? describe({kind:old.kind,terminals:pins}) : '—',describe(d),
      entityName(id),deviceIds,devices,'device/'+id,changed);
  }

  for (const {elementId,nodeId} of reverse.nodes) {
    const n = drawnNodes.get(nodeId), actual = nodes.get(nodeId), prior = oldNodes.get(nodeId);
    if (!n) continue;
    const before = prior && {kind:prior.kind,voltageV:prior.electrical.voltageV};
    const key = 'node/'+nodeId;
    if (!actual && !prior) {
      decide(key,elementId,n.name,'—',nodeText(n),'无','新建节点','drawing',['drawing']);
      nodes.set(nodeId,n);
    } else if (compare(key,elementId,n.name,before,signature(n),signature(actual),nodeText)==='drawing')
      nodes.set(nodeId,actual ? {...actual,...signature(n)} : n);
  }
  for (const {elementId,equipmentId:id} of reverse.devices) {
    const local = drawnDevices.get(id), actual = devices.get(id), prior = oldDevices.get(id);
    if (!local) continue;
    const key = 'device/'+id, title = entityName(id);
    if (!actual || actual.kind !== local.kind || actual.terminals.some(t =>
      endpoint(local,t.number)?.terminalId !== t.terminalId)) {
      // A changed set of terminal identities must be reviewed as one unit.
      const create = !actual && !prior;
      const showIds = actual?.kind===local.kind;
      const choice = decide(key,elementId,title,prior ? describe({kind:prior.kind,terminals:priorPins.get(id) || []},showIds) : '—',
        describe(local,showIds),describe(actual,showIds),
        create ? '新建设备' : actual ? '类型或端子冲突' : '模型已移除',create?'drawing':'',create?['drawing']:undefined);
      if (choice === 'drawing') devices.set(id,local);
      continue;
    }
    const terminals = actual.terminals.map(t => {
      const pin = endpoint(local,t.number);
      const identity = linkKey(id,t.terminalId);
      const old = oldLeads.get(identity);
      const previous = old?.startAnchor.terminal === t.number ? old.primaryRef.nodeId : undefined;
      const choice = compare('pin/'+identity,elementId,title+' · T'+t.number,previous,pin.nodeId,t.nodeId,
        nodeName,!pin.nodeId);
      if (choice === 'keep') omit.add(identity);
      return choice === 'drawing' ? {...t,nodeId:pin.nodeId} : t;
    });
    devices.set(id,{...actual,terminals});
  }
  const wiring = {...model,nodes:[...nodes.values()],devices:[...devices.values()]};
  const projected = wiring.devices.filter(d => deviceIds.has(d.equipmentId)).map(d => ({...d,
    terminals:d.terminals.map(t => {
      if (omit.has(linkKey(d.equipmentId,t.terminalId))) return {...t,nodeId:''};
      if (t.nodeId) nodeIds.add(t.nodeId);
      return t;
    })}));
  const visible = wiring.nodes.filter(n => nodeIds.has(n.nodeId));
  return {rows,wiring,subset:{devices:deviceIds,nodes:nodeIds,existing,
    wiring:{schemaVersion:1,devices:projected,nodes:visible}}};
}
