import {primaryWiringErrors} from '../equipment/primary-wiring.mjs';
import {kinds} from './model.mjs';
import {reciprocal,portOf} from './electrical-model.mjs';
import {electricalPins,conductors,transformers,sourceSymbols,switchKinds,earthSwitches} from './electrical-graph.mjs';

const titles=new Map(kinds.map(({kind,label})=>[kind,label]));
const location=(scene,e)=>({screenId:scene.screenId,elementId:e.id});
const pinKey=(owner,pin)=>owner.key+'/'+pin;
function uncertain(item,pin) {
  if (!item?.pins.includes(pin)) return;
  item.uncertainPins??=[];
  if (!item.uncertainPins.includes(pin)) item.uncertainPins.push(pin);
}

function component(key,label,kind,extras) {
  const item={key,label,kind,pins:[...electricalPins.get(kind)],locations:[],...extras};
  if (conductors.has(kind) || kind==='currentTransformer') item.conductor=true;
  else if (transformers.has(kind)) item.transfer=true;
  else if (earthSwitches.includes(kind)) item.earthSwitch=true;
  else if (switchKinds.includes(kind)) item.contact=true;
  else if (kind==='ground') item.ground=true;
  return item;
}

// A physical terminal has a single lead. Each sheet can show another view of
// that lead, but must not introduce a parallel path or bridge measuring pins.
function indexModel(directory,owners,items) {
  const devices=new Map(),nodes=new Map(),connections=new Map();
  if (directory?.primaryWiring) {
    const errors=primaryWiringErrors(directory);
    if (errors.length) throw Error(errors[0]);
    for (const n of directory.primaryWiring.nodes) {
      const item=component('node/'+n.nodeId,n.name,n.kind,{nodeId:n.nodeId,stationId:n.stationId,
        voltageV:n.voltageV,ratedPin:n.kind==='busbar'?0:1});
      nodes.set(n.nodeId,item);
      items.push(item);
    }
    for (const d of directory.primaryWiring.devices) {
      const {stationId,name}=owners.get(d.equipmentId);
      const item=component('device/'+d.equipmentId,name,d.kind,{equipmentId:d.equipmentId,stationId,
        pins:d.terminals.map(t=>t.number).sort((a,b)=>a-b)});
      devices.set(d.equipmentId,item);
      items.push(item);
      for (const terminal of d.terminals) {
        const node=nodes.get(terminal.nodeId);
        connections.set(pinKey(item,terminal.number),{device:item,terminal,node});
      }
    }
  }
  return {devices,nodes,connections};
}

function ordinaryLabel(e,n,owner,texts) {
  const name=owner?.name || e.text?.trim() || e.bindingSlot?.label || e.binding?.pointId;
  if (name) return name;
  const ref=e.primaryRef;
  if (ref?.role==='device' || ref?.role==='node') {
    const text=texts.get(ref.role+'Label/'+(ref.nodeId || e.equipmentId));
    if (text) return text;
  }
  return (titles.get(e.kind)||e.kind)+' '+n;
}

function anchorTarget(elements,anchor) {
  const item=elements.get(anchor?.elementId)?.item;
  if (!item || item.kind==='wire' || Object.keys(anchor).length!==2) return;
  const bus=item.kind==='busbar';
  if (bus && !(Number.isFinite(anchor.busRatio) && anchor.busRatio>=0 && anchor.busRatio<=1)) return;
  const pin=bus ? 0 : anchor.terminal;
  if (item.pins.includes(pin)) return {item,pin};
}

// Only explicit device/node references on a validated model have engineering
// identity. Without the directory (e.g. runtime), connectivity stays local to
// each sheet except at reciprocal, equal-voltage ports.
export function buildPowerNetwork(documents,directory=null) {
  if (documents.length>100) throw Error('电气分析超过 100 张画面上限。');
  const root=documents[0], projectId=directory?.projectId ?? root?.scene.projectId;
  const owners=new Map(directory?.equipment.map(d=>[d.equipmentId,d]));
  const items=[], links=[], issues=[], screens=new Map(), connected=new Set();
  let skipped=0;
  const {nodes,devices,connections}=indexModel(directory,owners,items);
  function issue(item,code,severity,message,where=item?.locations[0]) {
    issues.push({code,severity,message,key:item?.key,stationId:item?.stationId,...where});
  }
  function link(a,ap,b,bp,kind) {
    links.push({a:a.key,ap,b:b.key,bp,kind});
    connected.add(pinKey(a,ap));
    connected.add(pinKey(b,bp));
  }
  for (const {scene,revisionId,revisionRowVersion} of documents) {
    if (!projectId || scene.projectId!==projectId || revisionId!==root.revisionId ||
        revisionRowVersion!==root.revisionRowVersion || screens.has(scene.screenId))
      throw Error('画面重复或工程修订不一致，请重新读取全站接线。');
    const elements=new Map();
    screens.set(scene.screenId,elements);
    if (scene.collector) {skipped++;continue;}
    const texts=new Map();
    for (const e of scene.elements) {
      if (e.primaryRef?.role.endsWith('Label')) texts.set(e.primaryRef.role+'/'+(e.primaryRef.nodeId || e.equipmentId),e.text);
    }
    const counts=new Map();
    let plainLines=0,firstLine;
    for (const e of scene.elements) {
      if (!electricalPins.has(e.kind)) continue;
      if (elements.has(e.id)) throw Error('画面图元标识重复，无法核对接线。');
      const where=location(scene,e), ref=e.primaryRef, attr=e.electrical;
      // A decorative divider or legacy polyline with no declared endpoint
      // cannot establish a circuit or form an electrical island on its own.
      if (e.kind==='wire' && !ref && !e.startAnchor && !e.endAnchor) {
        firstLine??=where;
        plainLines++;
        continue;
      }
      const number=(counts.get(e.kind)||0)+1;
      counts.set(e.kind,number);
      const owner=owners.get(e.equipmentId);
      const entry={scene,e,where,number};
      elements.set(e.id,entry);
      if (e.kind==='wire') continue;
      let item;
      if (directory && ref) {
        item=ref.role==='device' ? devices.get(e.equipmentId) : nodes.get(ref.nodeId);
        if (!item || item.kind!==e.kind || ref.role==='node' && item.voltageV!==attr?.voltageV) {
          issue(item,'primaryMismatch','error','一次设备或节点与模型不一致，已隔离该图元。',where);
          if (item) for (const pin of item.pins) uncertain(item,pin);
          continue;
        }
      } else {
        item=component('element/'+scene.screenId+'/'+e.id,ordinaryLabel(e,number,owner,texts),e.kind,
          {stationId:owner?.stationId || scene.cadBackground?.stationId,equipmentId:e.equipmentId});
        items.push(item);
      }
      entry.item=item;
      item.locations.push(where);
      if (attr) {
        if (item.voltageV!==undefined && item.voltageV!==attr.voltageV) {
          uncertain(item,attr.terminal);
          issue(item,'voltage-conflict','error','同一设备在多张图上的额定电压不一致。',where);
        } else {
          item.voltageV=attr.voltageV;
          item.ratedPin=attr.terminal;
        }
        if (attr.role==='source') item.sourcePin=attr.terminal;
      }
    }
    if (plainLines) issue(null,'geometry-only','warning',plainLines+' 条线没有关联端子，未参与电气分析。',firstLine);
  }

  function wire(elements,{scene,e,where,number}) {
    const from=anchorTarget(elements,e.startAnchor), to=anchorTarget(elements,e.endAnchor);
    const ref=e.primaryRef;
    const connection=end=>end && connections.get(pinKey(end.item,end.pin));
    const model=connection(from)||connection(to);
    if (directory && (ref || model)) {
      const other=connection(from)?to:from;
      if (!model?.node || other?.item!==model.node || ref && (ref.role!=='lead' ||
          e.equipmentId!==model.device.equipmentId || ref.terminalId!==model.terminal.terminalId ||
          ref.nodeId!==model.node.nodeId || !connection(from))) {
        uncertain(from?.item,from?.pin);
        uncertain(to?.item,to?.pin);
        issue(model?.device,'primaryMismatch','error','引线的端子或接入节点与一次模型不一致，已隔离该线。',where);
        return;
      }
      if (!model.wire) {
        const {device,terminal}=model;
        model.wire=component('lead/'+device.equipmentId+'/'+terminal.terminalId,device.label+' · T'+terminal.number+' 引线',
          'wire',{stationId:device.stationId});
        items.push(model.wire);
      }
      model.wire.locations.push(where);
      return;
    }
    const item=component('element/'+scene.screenId+'/'+e.id,ordinaryLabel(e,number),'wire',
      {stationId:from?.item.stationId || to?.item.stationId || scene.cadBackground?.stationId});
    item.locations.push(where);
    items.push(item);
    for (const [index,target] of [from,to].entries()) {
      if (target) link(item,index+1,target.item,target.pin,'anchor');
      else {
        uncertain(item,index+1);
        issue(item,'loose-wire','warning',(index?'终点':'起点')+'未关联有效的一次端子。');
      }
    }
  }

  for (const elements of screens.values()) for (const row of elements.values()) {
    const {scene,e,item,where}=row;
    if (e.kind==='wire') wire(elements,row);
    if (!item || !portOf(e)) continue;
    const peer=screens.get(e.linkScreenId)?.get(e.electrical.peerId);
    const pin=e.electrical.terminal;
    if (!peer?.item || !reciprocal(scene,e,peer.scene,peer.e)) {
      uncertain(item,pin);
      issue(item,'missing-peer','error','跨图端口缺少互指的同压对端，按未知处理。',where);
    } else if (scene.screenId<peer.scene.screenId && item!==peer.item) {
      link(item,pin,peer.item,peer.e.electrical.terminal,'port');
    }
  }

  for (const {device,terminal,node,wire} of connections.values()) {
    if (!node) continue;
    if (wire) {
      link(wire,1,device,terminal.number,'anchor');
      link(wire,2,node,node.ratedPin,'anchor');
    } else link(device,terminal.number,node,node.ratedPin,'model');
  }
  for (const item of items) {
    const spare=item.pins.filter(pin=>!connected.has(pinKey(item,pin)) &&
      (connections.has(pinKey(item,pin)) || item.pins.length===1 || item.kind==='terminal' ||
       item.contact || item.transfer || pin===item.ratedPin || item.kind==='currentTransformer' && pin<=2));
    if (spare.length) issue(item,'loose-terminal','warning','未接线端子 '+spare.map(pin=>'T'+pin).join('、')+'。');
    if (!sourceSymbols.has(item.kind)) continue;
    if (item.kind==='generator' && item.sourcePin===undefined) {
      item.sourcePin=1;
      issue(item,'unconfigured-source','warning','发电机未指定供电测量，电源状态未知。');
    }
    const undeclared=item.pins.filter(pin=>pin!==item.sourcePin && connected.has(pinKey(item,pin)));
    if (undeclared.length) {
      for (const pin of undeclared) uncertain(item,pin);
      issue(item,'unconfigured-source','warning','接入的电源端子未指定供电测量。');
    }
  }
  return {items,links,issues,skipped};
}
