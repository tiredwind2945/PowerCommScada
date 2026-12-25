import {newStableId,validId,validateDirectory} from '../equipment/model.mjs';
import {emptyWiring,makePrimaryDevice,primaryKinds,primaryWiringErrors} from '../equipment/primary-wiring.mjs';

const templates={single:'单母线',sectioned:'单母线分段',double:'双母线',innerBridge:'内桥',outerBridge:'外桥'};
const bridge=id=>id==='innerBridge' || id==='outerBridge';
const reversible=new Set(['breaker','disconnector','fuse']);
const windings=new Set(['transformer','threeWindingTransformer']);
const by=(items,key)=>new Map(items.map(item=>[item[key],item]));
const normalize=s=>(s || '').normalize('NFC').trim().toLowerCase();
const fail=message=>{throw Error(message);};
const integer=(value,min,max)=>Number.isInteger(value) && value>=min && value<=max;
const voltage=value=>integer(value,1,2000000);
const allDevices=scheme=>scheme.bays.flatMap(b=>b.devices);

// Each node has one owning bay, including shared buses. Device terminals
// reference those nodes by ID. The array order of the other bays is editable.
function topology(draft) {
  const {templateId:id,bays}=draft;
  if (!Object.hasOwn(templates,id) || !Array.isArray(bays) || !bays.length || bays.length>256)
    fail('请选择有效的接线方案，间隔数应为 1～256。');
  const busCount=id==='single'?1:2,isBridge=bridge(id);
  const roles=new Map(),records=new Map(),feeders=new Set();
  for (const bay of bays) {
    if (!Array.isArray(bay.nodes) || !Array.isArray(bay.devices) ||
        !integer(bay.section,0,busCount-1) || !integer(bay.version,1,bay.kind==='feeder'?2:1) ||
        !integer(bay.spares,0,bay.kind==='bus'?51:0))
      fail('间隔所属母线、版本或预留列数无效。');
    if (bay.kind==='feeder') {
      if (feeders.has(normalize(bay.name))) fail('出线间隔 '+bay.name+' 重名，请重新编号。');
      feeders.add(normalize(bay.name));
    } else {
      const key=bay.kind+'/'+bay.section;
      if (roles.has(key)) fail(bay.name+' 的间隔重复。');
      roles.set(key,bay);
    }
    const nodes=by(bay.nodes,'role');
    if (nodes.size!==bay.nodes.length) fail(bay.name+' 的节点角色重复。');
    records.set(bay,{nodes,used:new Set(),edges:[]});
  }
  function node(bay,role) {
    const record=records.get(bay),item=record?.nodes.get(role);
    if (!item || !validId(item.nodeId)) fail((bay?.name || '方案')+' 缺少有效的 '+role+' 节点。');
    record.used.add(role);
    return item.nodeId;
  }
  const buses=Array.from({length:busCount},(_,i)=>node(roles.get('bus/'+i),'bus'));
  if (isBridge) {
    if (!roles.has('bridge/0') || [0,1].some(i=>!roles.has('incoming/'+i) || !roles.has('transformer/'+i)))
      fail('桥形接线需要两路进线、两台主变及一个桥断路器。');
  } else if (busCount===2 && !roles.has('tie/0')) fail('两段母线间需要分段或母联断路器。');
  for (const bay of bays) {
    const {section:i,kind}=bay,bus=buses[i];
    const n=role=>node(bay,role);
    const edge=(role,kind,...nodes)=>records.get(bay).edges.push({role,kind,nodes});
    switch (kind) {
      case 'bus': break;
      case 'incoming': edge('breaker','breaker',n('source'),isBridge?n('hv'):bus);break;
      case 'tie':
        if (isBridge || busCount!==2 || i!==0) fail('当前方案不支持此分段或母联位置。');
        edge('breaker','breaker',...buses);break;
      case 'bridge':
        if (!isBridge || i!==0) fail('当前方案不支持此桥断路器位置。');
        edge('breaker','breaker',...[0,1].map(k=>node(roles.get('incoming/'+k),id==='innerBridge'?'hv':'source')));
        break;
      case 'feeder':
        if (id==='double' && i!==0) fail('双母线出线应同时接至两条母线，不能单独归属第二条母线。');
        edge('isolator','disconnector',bus,n('middle'));
        if (id==='double') edge('selectorB','disconnector',buses[1],n('middle'));
        edge('breaker','breaker',n('middle'),n('end'));
        if (bay.version===2) edge('lineIsolator','disconnector',n('end'),n('tail'));
        break;
      case 'transformer': {
        const high=isBridge?node(roles.get('incoming/'+i),'hv'):bus;
        const low=isBridge?bus:n('low');
        if (records.get(bay).nodes.has('medium')) edge('transformer','threeWindingTransformer',high,n('medium'),low);
        else edge('transformer','transformer',high,low);
        break;
      }
      case 'pt':
        edge('fuse','fuse',bus,n('tap'));
        edge('pt','voltageTransformer',n('tap'));
        break;
      case 'earth': edge('earth','earthingSwitch',bus);break;
      default: fail('不支持的间隔类型。');
    }
  }
  for (const [bay,{nodes,used}] of records) if (nodes.size!==used.size)
    fail(bay.name+' 有未使用的节点，请核对间隔版本。');
  return records;
}

// Draft-only annotations (device code, node name and voltage) are stripped
// when compiling. The instance never stores a live point or a source role.
export function buildScheme(spec) {
  const {stationId,templateId:id,version=1,first=101,feeders=[0,0],spares=[0,0]}=spec;
  if (!validId(stationId) || !Object.hasOwn(templates,id) || !integer(version,1,2))
    fail('请选择有效的站点、接线方式与方案版本。');
  const split=id!=='single',isBridge=bridge(id);
  const transformer=spec.transformer ?? (isBridge?'transformer':'none');
  if (!(windings.has(transformer) || transformer==='none' && !isBridge))
    fail('请选择主变类型，桥形接线需要两台主变。');
  const high=spec.voltageV ?? (isBridge?110000:10000);
  const low=spec.lowV ?? (high>10000?10000:400),medium=spec.mediumV ?? (high>35000?35000:3000);
  if (!voltage(high) || transformer!=='none' && (!voltage(low) || low>=high) ||
      transformer==='threeWindingTransformer' && (!voltage(medium) || medium>=high || medium<=low))
    fail('请按高、中、低压侧递减填写 1～2000000 V 的整数电压。');
  const busV=isBridge?low:high;
  if (!/^\d{1,12}$/.test(first) || !Array.isArray(feeders) || !Array.isArray(spares) ||
      [feeders,spares].some(a=>a.length>2 || a.some(v=>!integer(v,0,51))))
    fail('请核对出线起始编号、回数和预留列数。');
  const bays=[];
  function add(kind,section,name) {
    const bay={bayId:newStableId('bay'),kind,name,section,version:kind==='feeder'?version:1,
      spares:kind==='bus'?spares[section]??0:0,nodes:[],devices:[]};
    bays.push(bay);
    return bay;
  }
  const at=(bay,role,name,voltageV=busV)=>bay.nodes.push({role,nodeId:newStableId('node'),name,
    kind:role==='bus'?'busbar':'junction',voltageV});
  for (let i=0;i<(split?2:1);i++) {
    const title=split?(i?'Ⅱ':'Ⅰ')+(id==='double'?'':'段')+'母线':'母线';
    at(add('bus',i,title),'bus',title);
  }
  if (split) add(isBridge?'bridge':'tie',0,isBridge?'桥断路器':id==='double'?'母联':'分段');
  let offset=0;
  for (let i=0;i<(split?2:1);i++) {
    const prefix=(i+1)+' 号';
    if (isBridge || spec.incoming) {
      const bay=add('incoming',i,prefix+'进线');
      at(bay,'source',prefix+'电源侧',high);
      if (isBridge) at(bay,'hv',prefix+'主变高压侧',high);
    }
    if (transformer!=='none') {
      const bay=add('transformer',i,prefix+'主变');
      if (transformer==='threeWindingTransformer') at(bay,'medium',prefix+'主变中压侧',medium);
      if (!isBridge) at(bay,'low',prefix+'主变低压侧',low);
    }
    if (spec.pt) at(add('pt',i,prefix+' PT'),'tap',prefix+' PT 一次侧');
    if (spec.earth) add('earth',i,prefix+'接地支路');
    if (id==='double' && i===1) continue;
    for (let j=0;j<(feeders[i]??0);j++) {
      const number=String(Number(first)+offset++).padStart(String(first).length,'0');
      if (number.length>12) fail('出线编号超出 12 位，请调整起始编号。');
      const bay=add('feeder',i,number);
      at(bay,'middle',number+' 中间点');
      at(bay,'end',number+' 线路侧');
      if (version===2) at(bay,'tail',number+' 出线端');
    }
  }
  const draft={schemaVersion:1,instanceId:newStableId('scheme'),stationId,templateId:id,
    version:Math.max(...bays.map(b=>b.version)),name:spec.name??templates[id]+'接线方案',bays};
  return assignSchemeRoles(draft);
}

// Both the parameter editor and a portable station template supply bays and
// nodes. Derive all device roles, suggested codes and edges from one recipe.
export function assignSchemeRoles(draft) {
  const id=draft.templateId;
  const bays=Array.from(topology(draft),([bay,{edges}])=>{
    const i=bay.section+1,n=bay.name;
    const code={incoming:'IN'+i,tie:'SEC',bridge:'BR',feeder:'QF'+n};
    const byRole={breaker:code[bay.kind],isolator:'QS'+n,selectorB:'QS'+n+'B',lineIsolator:'QS'+n+'L',
      transformer:'T'+i,fuse:'FU'+i,pt:'PT'+i,earth:'ES'+i};
    const text={isolator:id==='double'?'Ⅰ母隔离开关':'母线侧隔离开关',selectorB:'Ⅱ母隔离开关',lineIsolator:'线路侧隔离开关'};
    const devices=edges.map(({role,kind,nodes})=>({
      role,kind,code:byRole[role],label:text[role] || primaryKinds[kind],equipmentId:'',
      terminals:nodes.map(nodeId=>({terminalId:'',nodeId}))
    }));
    return {...bay,devices};
  });
  if (!bays.some(b=>b.devices.length)) fail('请至少选择一个进线、出线或设备间隔。');
  return {...draft,bays};
}

function context(directory,draft) {
  const {stationId,instanceId}=draft;
  if (!directory.stations.some(s=>s.stationId===stationId)) fail('接线方案所属站点不存在。');
  const error=primaryWiringErrors(directory)[0];
  if (error) fail(error);
  const wiring=directory.primaryWiring || emptyWiring(),schemes=wiring.schemes || [];
  const prior=schemes.find(s=>s.instanceId===instanceId);
  if (prior && (prior.stationId!==stationId || prior.templateId!==draft.templateId))
    fail('方案实例的所属站点或接线方式已变化。');
  const used=new Set(schemes.filter(s=>s!==prior).flatMap(allDevices).map(d=>d.equipmentId));
  const areas=by(directory.areas,'areaId');
  function area(item) {
    let target=areas.get(item?.areaId);
    for (let i=0;i<8 && target;i++) {
      if (target.type==='bay') return target.areaId;
      target=areas.get(target.parentAreaId);
    }
  }
  return {wiring,schemes,prior,used,area,devices:by(wiring.devices,'equipmentId'),nodes:by(wiring.nodes,'nodeId'),
    equipment:by(directory.equipment.filter(d=>d.stationId===stationId),'equipmentId')};
}

export function suggestScheme(directory,draft) {
  const {equipment,used,devices,area}=context(directory,draft);
  const codes=new Map();
  for (const item of equipment.values()) {
    const code=normalize(item.code);
    if (code) codes.set(code,codes.has(code)?null:item);
  }
  for (const d of allDevices(draft)) if (d.equipmentId) used.add(d.equipmentId);
  const bays=draft.bays.map(b=>{
    const matches=b.devices.map(d=>{
      if (d.equipmentId) return d;
      const item=codes.get(normalize(d.code)),actual=devices.get(item?.equipmentId);
      if (!item || item.category!==d.kind || used.has(item.equipmentId) ||
          actual && (actual.kind!==d.kind || actual.terminals.some(t=>t.nodeId))) return d;
      return {...d,equipmentId:item.equipmentId};
    });
    if (new Set(matches.map(d=>area(equipment.get(d.equipmentId))).filter(Boolean)).size>1) return b;
    for (const d of matches) if (d.equipmentId) used.add(d.equipmentId);
    return {...b,devices:matches};
  });
  return {...draft,bays};
}

// A confirmed baseline and the actual wiring may differ after a manual
// change. Only the separate conflict resolution step may advance that baseline.
function checkUpgrade(prior,draft,devices) {
  if (!prior) return;
  const next=by(draft.bays,'bayId');
  for (const bay of prior.bays) {
    const b=next.get(bay.bayId);
    if (!b || b.kind!==bay.kind || b.section!==bay.section || b.version<bay.version)
      fail(bay.name+' 不允许通过升级移除、降版或跨段改接。');
    for (const n of bay.nodes) if (!b.nodes.some(v=>v.role===n.role && v.nodeId===n.nodeId))
      fail(bay.name+' 原有连接节点已变化，请重新核对。');
    for (const d of bay.devices) {
      if (!b.devices.some(v=>v.role===d.role && v.equipmentId===d.equipmentId))
        fail(bay.name+' 原有设备或角色已变化，请重新核对。');
      const actual=devices.get(d.equipmentId);
      for (const t of d.terminals) if (!actual?.terminals.some(p=>p.terminalId===t.terminalId && p.nodeId===t.nodeId))
        fail(bay.name+' 的 '+d.equipmentId+' 存在接线差异，请先处理版本冲突。');
    }
  }
}

// Establish a one-to-one correspondence from proposed node IDs to existing
// physical nodes using only selected equipment and fixed terminal identities.
function resolveNodes(draft,records,nodes,edges) {
  const expected=new Map(),resolved=new Map(),owners=new Map();
  function fits(target,id) {
    if (!id) return true;
    const n=nodes.get(id),description=expected.get(target);
    return n && n.stationId===draft.stationId && n.kind===description.kind && n.voltageV===description.voltageV &&
      (!resolved.has(target) || resolved.get(target)===id) && (!owners.has(id) || owners.get(id)===target);
  }
  function claim(target,id) {
    if (!fits(target,id)) fail('节点引用重复、跨站或与方案电压及类型不符。');
    resolved.set(target,id);
    owners.set(id,target);
  }
  for (const [bay] of records) for (const n of bay.nodes) {
    if (expected.has(n.nodeId)) fail(bay.name+' 重复使用同一连接节点。');
    const saved=nodes.get(n.nodeId);
    const kind=n.role==='bus'?'busbar':'junction',voltageV=n.voltageV??saved?.voltageV;
    if (n.kind && n.kind!==kind || !voltage(voltageV)) fail(bay.name+' 的节点类型或电压无效。');
    expected.set(n.nodeId,{nodeId:n.nodeId,kind,voltageV,name:n.name??saved?.name,stationId:draft.stationId});
    if (saved) claim(n.nodeId,n.nodeId);
  }
  const pending=new Set(edges.filter(e=>e.actual.some(t=>t.nodeId)));
  while (pending.size) {
    const count=pending.size;
    for (const edge of pending) {
      const {actual,targets,kind,fixed,title}=edge;
      const forward=actual.every((t,i)=>fits(targets[i],t.nodeId));
      const backward=!fixed && reversible.has(kind) && actual.every((t,i)=>fits(targets[1-i],t.nodeId));
      if (!forward && !backward) fail(title+' 与已有端子接线冲突，不能自动改接。');
      if (forward && backward) continue;
      if (backward) edge.targets=[...targets].reverse();
      actual.forEach((t,i)=>{if (t.nodeId) claim(edge.targets[i],t.nodeId);});
      pending.delete(edge);
    }
    if (pending.size===count) fail([...pending][0].title+' 已接端子方向不唯一，请明确接点后再生成。');
  }
  for (const {kind,targets,title} of edges) {
    const volts=targets.map(id=>expected.get(id).voltageV);
    if (windings.has(kind) && volts.some((v,i)=>i && v>=volts[i-1]))
      fail(title+' 的高、中、低压端子顺序或电压不符。');
  }
  return {expected,resolved};
}

export function compileScheme(directory,draft,{stationDevices}={}) {
  const {wiring,prior,schemes,used,devices,nodes,equipment,area}=context(directory,draft);
  const records=topology(draft);
  checkUpgrade(prior,draft,devices);
  const issues=[],edges=[],claimed=new Set();
  for (const [bay,record] of records) {
    const selected=by(bay.devices,'role');
    if (selected.size!==record.edges.length || selected.size!==bay.devices.length)
      fail(bay.name+' 的设备角色重复或缺失。');
    const areas=new Set();
    for (const spec of record.edges) {
      const {role,kind}=spec;
      const d=selected.get(role),id=d?.equipmentId,item=equipment.get(id),model=devices.get(id);
      const title=bay.name+' · '+(d?.label || primaryKinds[kind]);
      if (!item) fail(title+' 请选择本站已有的设备。');
      if (used.has(id)) fail(title+' 已属于其他方案实例。');
      if (claimed.has(id)) fail(title+' 重复选择同一设备。');
      claimed.add(id);
      if (area(item)) areas.add(area(item));
      if (d.kind && d.kind!==kind || model && model.kind!==kind ||
          !model && Object.hasOwn(primaryKinds,item.category) && item.category!==kind)
        fail(title+' 的设备类型与方案不符。');
      if (d.code && normalize(d.code)!==normalize(item.code))
        issues.push(title+' 所选设备编码为 '+(item.code || id)+'，请核对。');
      const actual=model?[...model.terminals].sort((a,b)=>a.number-b.number):[];
      const pins=d.terminals;
      if (!Array.isArray(pins) || pins.length!==spec.nodes.length)
        fail(title+' 端子数量与方案不符。');
      const fixed=pins.some(t=>t.terminalId);
      const targets=fixed?actual.map(t=>pins.find(p=>p.terminalId===t.terminalId)?.nodeId):pins.map(t=>t.nodeId);
      if (targets.length!==spec.nodes.length || !spec.nodes.every((nodeId,i)=>targets[i]===nodeId) &&
          !(reversible.has(kind) && targets[0]===spec.nodes[1] && targets[1]===spec.nodes[0]))
        fail(title+' 端子标识或接点与方案不符。');
      edges.push({title,kind,bay,d,model,actual,targets,fixed});
    }
    if (areas.size>1) fail(bay.name+' 的设备分属不同间隔，请重新选择。');
  }
  if (!edges.length) fail('方案至少需要一台设备。');
  const {expected,resolved}=resolveNodes(draft,records,nodes,edges);
  const resolve=id=>resolved.get(id) || id;
  const finalNodes=[...wiring.nodes],finalDevices=new Map(devices),references=new Map();
  const external=new Set(),nameKey=n=>n.voltageV+'/'+normalize(n.name);
  const names=new Set(wiring.nodes.filter(n=>n.stationId===draft.stationId).map(nameKey));
  const newBreakers=edges.filter(e=>e.kind==='breaker' && (!e.model || e.actual.some(t=>!t.nodeId)));
  for (const d of wiring.devices) {
    if (claimed.has(d.equipmentId)) continue;
    // During a multi-scheme import a shared junction (for example the
    // transformer's LV side) can have an owner on another selected sheet.
    // Only the station compiler verifies their common, bijective node map.
    if (!stationDevices?.has(d.equipmentId))
      for (const t of d.terminals) if (t.nodeId) external.add(t.nodeId);
    if (d.kind!=='breaker' || d.terminals.some(t=>!t.nodeId)) continue;
    const ends=d.terminals.map(t=>nodes.get(t.nodeId));
    for (const {bay,targets,title} of newBreakers) {
      if (ends.every(n=>targets.some(id=>resolve(id)===n.nodeId)))
        fail(title+' 的两端已有断路器，请复用已有设备或先核对接线。');
      if (bay.kind==='incoming' && ends.some(n=>n.kind==='junction') &&
          ends.some(n=>n.kind==='busbar' && targets.some(id=>resolve(id)===n.nodeId)))
        fail(title+' 所接母线已有直连断路器，请先核对原有进线。');
    }
  }
  for (const [id,node] of expected) {
    if (!resolved.has(id)) {
      if (names.has(nameKey(node))) issues.push(node.name+' 与本站同电压节点重名，本次新建独立节点，请核对。');
      names.add(nameKey(node));
      finalNodes.push(node);
    } else if (external.has(resolve(id))) {
      const title=nodes.get(resolve(id)).name;
      if (node.kind==='junction' && edges.some(e=>e.targets.some((target,i)=>target===id && !e.actual[i]?.nodeId)))
        fail(title+' 已连接其他设备，不能直接扩建该间隔。');
      issues.push(title+' 另有方案外设备接入，保留已有接线。');
    }
  }
  const previous=by(prior?allDevices(prior):[],'equipmentId');
  for (const {model,d,kind,targets} of edges) {
    const device=model || makePrimaryDevice(d.equipmentId,kind);
    if (device.terminals.some(t=>!t.nodeId)) {
      const terminals=device.terminals.map(t=>t.nodeId?t:{...t,nodeId:resolve(targets[t.number-1])});
      finalDevices.set(d.equipmentId,{...device,terminals});
    }
    const {terminals}=finalDevices.get(d.equipmentId);
    const pins=[...terminals].sort((a,b)=>a.number-b.number).map(({terminalId,nodeId})=>({terminalId,nodeId}));
    const slots=d.slots ?? previous.get(d.equipmentId)?.slots;
    references.set(d,{role:d.role,equipmentId:d.equipmentId,terminals:pins,...(slots && {slots})});
  }
  const {schemaVersion,instanceId,stationId,name,templateId,version}=draft;
  const bays=draft.bays.map(({bayId,kind,section,name,version,spares,nodes,devices})=>({
    bayId,kind,section,name,version,spares,nodes:nodes.map(({role,nodeId})=>({role,nodeId:resolve(nodeId)})),
    devices:devices.map(d=>references.get(d))
  }));
  const scheme={schemaVersion,instanceId,stationId,name,templateId,version,bays};
  const primaryWiring={...wiring,nodes:finalNodes,devices:[...finalDevices.values()],
    schemes:prior?schemes.map(s=>s===prior?scheme:s):[...schemes,scheme]};
  const candidate={...directory,primaryWiring};
  const error=validateDirectory(candidate)[0];
  if (error) fail(error);
  return {directory:candidate,scheme,issues};
}
