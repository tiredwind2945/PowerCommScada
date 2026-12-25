import {newStableId} from '../equipment/model.mjs';
import {emptyWiring,makePrimaryDevice,primaryKinds,primaryWiringErrors} from '../equipment/primary-wiring.mjs';

// This local v1 recipe produces the existing primaryWiring v1 payload. It
// neither grants a source role to a supply-side node nor assigns any points.
const voltageV=10000;
const normalized=s=>(s||'').normalize('NFC').trim().toLowerCase();
const fail=message=>{throw new Error(message);};
const index=(items,key)=>new Map(items.map(item=>[item[key],item]));
const pin=(device,number)=>device.terminals.find(t=>t.number===number);
const other=(d,id)=>d.terminals.find(t=>t.nodeId!==id)?.nodeId;
const differentCode=(item,expected)=>{
  const code=normalized(item?.code);
  return /^(?:q[fs]\d+|in[12]|sec)$/.test(code) && code!==expected;
};
const numberOf=(first,offset,number)=>{
  const base=String(first);
  if (number!==undefined && number!==null) return String(number).trim();
  return /^\d{1,12}$/.test(base) ? String(Number(base)+offset).padStart(base.length,'0') : '';
};

function stationContext(directory,stationId) {
  if (!directory.stations.some(s=>s.stationId===stationId)) fail('请选择标准接线所属站点。');
  const [error]=primaryWiringErrors(directory);
  if (error) fail(error);
  const wiring=directory.primaryWiring || emptyWiring();
  const nodes=index(wiring.nodes,'nodeId'),devices=index(wiring.devices,'equipmentId');
  const equipment=index(directory.equipment.filter(e=>e.stationId===stationId),'equipmentId');
  const linked=new Map();
  for (const d of wiring.devices) for (const t of d.terminals) if (t.nodeId) {
    if (!linked.has(t.nodeId)) linked.set(t.nodeId,[]);
    linked.get(t.nodeId).push(d);
  }
  return {wiring,nodes,devices,equipment,linked};
}

function bayOf(directory) {
  const areas=index(directory.areas || [],'areaId');
  return item=>{
    let area=areas.get(item?.areaId);
    for (let i=0;area && i<8;i++) {
      if (area.type==='bay') return area.areaId;
      area=areas.get(area.parentAreaId);
    }
  };
}

// Suggestions need a unique station code AND an explicit device category.
// Never consume a device already wired elsewhere or use list position as ID.
export function suggestStandard(directory,stationId,plan,first=plan.first??101) {
  const {equipment,devices}=stationContext(directory,stationId);
  const codes=new Map(),used=new Set([plan.tieId]);
  const bay=bayOf(directory);
  for (const e of equipment.values()) {
    const code=normalized(e.code);
    if (code) codes.set(code,codes.has(code)?null:e);
  }
  for (const s of plan.sections) {
    if (s.incoming) used.add(s.incoming.equipmentId);
    for (const f of s.feeders) {used.add(f.isolatorId);used.add(f.breakerId);}
  }
  function choice(code,kind,prior) {
    if (prior) return prior;
    const e=codes.get(normalized(code)),device=devices.get(e?.equipmentId);
    if (!e || used.has(e.equipmentId) || e.category!==kind ||
        device && (device.kind!==kind || device.terminals.some(t=>t.nodeId))) return '';
    used.add(e.equipmentId);
    return e.equipmentId;
  }
  let offset=0;
  const sections=plan.sections.map((s,i)=>({...s,
    incoming:s.incoming?{...s.incoming,equipmentId:choice('IN'+(i+1),'breaker',s.incoming.equipmentId)}:null,
    feeders:s.feeders.map(f=>{
      const number=numberOf(first,offset++,f.number);
      // A manually chosen QF110 on row 101 is not authority to join it
      // automatically to QS101. Leave its companion for explicit selection.
      if (!/^\d{1,12}$/.test(number) || differentCode(equipment.get(f.isolatorId),'qs'+number) ||
          differentCode(equipment.get(f.breakerId),'qf'+number)) return {...f};
      const isolatorId=choice('QS'+number,'disconnector',f.isolatorId);
      const breakerId=choice('QF'+number,'breaker',f.breakerId);
      const a=bay(equipment.get(isolatorId)),b=bay(equipment.get(breakerId));
      return a && b && a!==b ? {...f} : {...f,isolatorId,breakerId};
    })
  }));
  return {...plan,first,sections,tieId:sections.length===2?choice('SEC','breaker',plan.tieId):''};
}

// Identify roles from the graph only. Endpoint numbers are not a direction
// convention for previously wired equipment. The model's order breaks ties
// between columns, never between competing electrical connections.
export function recognizeStandard(directory,stationId) {
  const {wiring,nodes,equipment,linked}=stationContext(directory,stationId);
  const buses=wiring.nodes.filter(n=>n.stationId===stationId && n.voltageV===voltageV && n.kind==='busbar');
  if (!buses.length) return null;
  if (buses.length>2) fail('本站有多条 10 kV 母线，请手工选择本次方案的母线和间隔。');
  let tieId='';
  if (buses.length===2) {
    const ties=(linked.get(buses[0].nodeId)||[]).filter(d=>d.kind==='breaker' &&
      other(d,buses[0].nodeId)===buses[1].nodeId);
    if (ties.length!==1) fail('两段母线间未找到唯一的分段断路器，请核对后手工选择。');
    tieId=ties[0].equipmentId;
    if (pin(ties[0],1).nodeId!==buses[0].nodeId) buses.reverse();
  }
  const sections=buses.map(({nodeId,name})=>{
    const feeders=[];
    let incoming=null;
    for (const d of linked.get(nodeId)||[]) {
      const id=d.equipmentId;
      if (id===tieId || !['breaker','disconnector'].includes(d.kind)) continue;
      const endpoint=other(d,nodeId),nearby=linked.get(endpoint)||[];
      const title=name+' · '+equipment.get(id).name;
      if (nodes.get(endpoint)?.kind!=='junction') fail(title+' 缺少独立连接点，请核对该支路。');
      if (d.kind==='breaker') {
        if (incoming || nearby.length!==1) fail(title+' 无法唯一识别进线，请手工选择进线断路器。');
        incoming={equipmentId:id,sourceId:endpoint,sourceName:nodes.get(endpoint).name};
        continue;
      }
      const breaker=nearby.find(e=>e.kind==='breaker');
      if (!breaker || nearby.length!==2) fail(title+' 中间点未唯一连接到出线断路器，请手工核对间隔。');
      const breakerId=breaker.equipmentId,endId=other(breaker,endpoint);
      if (nodes.get(endId)?.kind!=='junction') fail(title+' 缺少明确的线路侧连接点。');
      const feeder={isolatorId:id,breakerId,middleId:endpoint,endId,
        middleName:nodes.get(endpoint).name,endName:nodes.get(endId).name};
      const number=/^qs(\d{1,12})$/.exec(normalized(equipment.get(id).code))?.[1];
      if (number && normalized(equipment.get(breakerId).code)==='qf'+number) feeder.number=number;
      feeders.push(feeder);
    }
    return {nodeId,name,incoming,feeders,spares:0};
  });
  // Labels absent from saved wiring may be generated for the preview, but
  // must not collide with another feeder's explicitly recovered code.
  const feeders=sections.flatMap(s=>s.feeders);
  const taken=new Set(feeders.map(f=>f.number));
  let ordinal=101;
  for (const f of feeders) if (!f.number) {
    while (taken.has(String(ordinal))) ordinal++;
    f.number=String(ordinal++);
  }
  // Check uniqueness of all roles, including shared junctions between bays.
  return compileStandard(directory,stationId,{sections,tieId}).plan;
}

// A node may be referenced by two terminals within one bay or by many
// branches on a bus. Claims from different node roles must never coalesce.
export function compileStandard(directory,stationId,plan) {
  const {wiring,nodes,devices,equipment,linked}=stationContext(directory,stationId);
  const {sections,tieId='',first=101}=plan;
  if (!Array.isArray(sections) || ![1,2].includes(sections.length)) fail('请选择单母线或单母线分段。');
  if (sections.length===1 && tieId) fail('单母线方案不设置分段开关。');
  if (plan.voltageV!==undefined && plan.voltageV!==voltageV) fail('标准方案仅支持 10 kV。');
  const requests=[],owners=new Map(),edges=new Map(),issues=[],numbers=new Set();
  const bay=bayOf(directory);
  function node(title,id,name,kind='junction',internal=false) {
    const role={title,kind,name,internal,refs:[]};
    requests.push(role);
    if (id) claim(role,id);
    return role;
  }
  function claim(role,id) {
    const found=nodes.get(id);
    if (!found || found.stationId!==stationId || found.kind!==role.kind || found.voltageV!==voltageV)
      fail(role.title+' 必须引用本站 10 kV '+(role.kind==='busbar'?'母线':'连接点')+'。');
    if (owners.has(id) && owners.get(id)!==role)
      fail(role.title+' 与 '+owners.get(id).title+' 重复使用节点“'+found.name+'”。');
    owners.set(id,role);
    role.id=id;
    role.name=found.name;
  }
  function connect(title,equipmentId,a,b,expectedCode,kind='breaker') {
    const item=equipment.get(equipmentId),prior=devices.get(equipmentId);
    if (!item) fail(title+' 请选择本站已有的'+primaryKinds[kind]+'。');
    if (edges.has(equipmentId)) fail(title+' 与 '+edges.get(equipmentId).title+' 重复选择设备“'+item.name+'”。');
    const actual=prior?.kind || item.category;
    if (Object.hasOwn(primaryKinds,actual) && actual!==kind) fail(title+' 的设备“'+item.name+'”不是'+primaryKinds[kind]+'。');
    const existing=prior?[pin(prior,1).nodeId,pin(prior,2).nodeId]:[];
    const connected=!!(existing[0] && existing[1]);
    if (!connected && differentCode(item,expectedCode))
      issues.push(title+' 选择的设备编码为 '+item.code+'，请核对设备与回路。');
    edges.set(equipmentId,{equipmentId,title,kind,prior,existing,connected,targets:[a,b]});
    a.refs.push(equipmentId);b.refs.push(equipmentId);
  }
  let offset=0;
  const buses=sections.map((s,i)=>{
    const title=sections.length===1?'母线':i?'Ⅱ段母线':'Ⅰ段母线';
    return node(title,s.nodeId,s.name??title,'busbar');
  });
  if (buses.length===2) connect('分段开关',tieId,buses[0],buses[1],'sec');
  const groups=sections.map((section,i)=>{
    const {incoming,feeders,spares=0}=section,bus=buses[i];
    if (!Number.isInteger(spares) || spares<0 || spares>512) fail(bus.title+' 的预留间隔须为 0～512 的整数。');
    if (!Array.isArray(feeders) || feeders.length>256) fail(bus.title+' 的出线清单无效或设备数超过 512 项。');
    let source;
    if (incoming) {
      source=node(bus.title+'进线电源侧',incoming.sourceId,incoming.sourceName??(i+1)+' 号电源侧');
      connect(bus.title+'进线',incoming.equipmentId,source,bus,'in'+(i+1));
    }
    const columns=feeders.map(f=>{
      const number=numberOf(first,offset++,f.number);
      if (!/^\d{1,12}$/.test(number)) fail(bus.title+' 出线编号须为 1～12 位数字。');
      if (numbers.has(number)) fail('出线编号 '+number+' 重复，请重新编号。');
      numbers.add(number);
      const title=bus.title+' · '+number+' 回',a=bay(equipment.get(f.isolatorId)),b=bay(equipment.get(f.breakerId));
      if (a && b && a!==b) fail(title+' 的隔离开关和断路器分属不同间隔。');
      const middle=node(title+'中间点',f.middleId,f.middleName??number+' 中间点','junction',true);
      const end=node(title+'线路侧',f.endId,f.endName??number+' 线路侧');
      connect(title+'隔离开关',f.isolatorId,bus,middle,'qs'+number,'disconnector');
      connect(title+'断路器',f.breakerId,middle,end,'qf'+number);
      return {feeder:f,middle,end,number};
    });
    return {bus,source,columns,section,spares};
  });

  // Infer orientation only from existing, numbered terminal connections.
  // A tie or a breaker between two junctions may become unambiguous once
  // its neighbouring switches establish their own endpoints.
  function fits(role,id) {
    if (!id) return true;
    const n=nodes.get(id);
    return (!role.id || role.id===id) && (!owners.has(id) || owners.get(id)===role) &&
      n?.stationId===stationId && n.kind===role.kind && n.voltageV===voltageV;
  }
  const pending=new Set([...edges.values()].filter(e=>e.existing.some(Boolean)));
  while (pending.size) {
    const count=pending.size;
    for (const edge of pending) {
      const [a,b]=edge.targets,[x,y]=edge.existing;
      const forward=fits(a,x) && fits(b,y),backward=fits(b,x) && fits(a,y);
      if (!forward && !backward)
        fail(edge.title+' 与原接线冲突，请到一次接线模型核对端子，无法自动改接。');
      if (forward && backward) continue;
      if (backward) edge.targets=[b,a];
      edge.existing.forEach((id,i)=>{if (id) claim(edge.targets[i],id);});
      pending.delete(edge);
    }
    if (count===pending.size) fail([...pending][0].title+' 端子方向不明确，请先指定连接节点或核对原接线。');
  }

  // Replacing a role in the wizard does not retire its old equipment.
  // Never add a parallel tie or second incomer as a side effect.
  for (const {bus,source,section} of groups) {
    if (!bus.id) continue;
    for (const d of linked.get(bus.id)||[]) {
      if (d.kind!=='breaker' || edges.has(d.equipmentId)) continue;
      const far=other(d,bus.id);
      if (!far) continue;
      if (buses.some(b=>b.id===far) && !edges.get(tieId)?.connected)
        fail('两段母线已有分段断路器，请复用原设备或先在一次接线模型改接。');
      if (source && nodes.get(far).kind==='junction' && linked.get(far).length===1 &&
          !edges.get(section.incoming.equipmentId).connected)
        fail(bus.title+' 已有直连断路器，请先核对进线，避免新增第二路进线。');
    }
  }
  const nextNodes=[...wiring.nodes];
  const names=new Set(wiring.nodes.filter(n=>n.stationId===stationId && n.voltageV===voltageV)
    .map(n=>normalized(n.name)));
  for (const role of requests) {
    if (role.id) {
      const attached=linked.get(role.id)||[];
      const extra=attached.filter(d=>!role.refs.includes(d.equipmentId));
      if (extra.length && role.internal) fail(role.title+' 另有设备接入，无法作为独立间隔中间点。');
      if (role.kind==='junction' && attached.length===extra.length && extra.some(d=>d.kind==='breaker'))
        fail(role.title+' 已连接其他断路器，请先在一次接线模型核对该连接点。');
      if (extra.length) issues.push(role.title+' 另有 '+extra.length+' 个设备接入，保留原有接线。');
    } else {
      const name=typeof role.name==='string'?role.name.trim():'';
      if (!name || name.length>128) fail(role.title+' 名称须为 1～128 个字符。');
      if (names.has(normalized(name))) fail(role.title+' 与已有节点“'+name+'”重名，请明确选择原节点或更改名称。');
      names.add(normalized(name));
      role.name=name;
      role.id=newStableId('node');
      nextNodes.push({nodeId:role.id,stationId,kind:role.kind,name,voltageV});
    }
  }
  const nextDevices=new Map(devices);
  for (const {prior,equipmentId,kind,targets} of edges.values()) {
    const d=prior || makePrimaryDevice(equipmentId,kind);
    if (prior && d.terminals.every(t=>t.nodeId)) continue;
    const terminals=d.terminals.map(t=>t.nodeId?t:{...t,nodeId:targets[t.number-1].id});
    nextDevices.set(equipmentId,{...d,terminals});
  }
  const changed=nextNodes.length!==wiring.nodes.length || nextDevices.size!==wiring.devices.length ||
    wiring.devices.some(d=>d!==nextDevices.get(d.equipmentId));
  const result=changed?{...directory,primaryWiring:{...wiring,nodes:nextNodes,devices:[...nextDevices.values()]}}:directory;
  const [error]=primaryWiringErrors(result);
  if (error) fail(error);
  if (new TextEncoder().encode(JSON.stringify(result)).length>2*1024*1024) fail('设备目录超过 2 MiB。');
  const resolved=groups.map(({bus,source,columns,section,spares})=>({
    ...section,nodeId:bus.id,name:bus.name,spares,
    incoming:source?{...section.incoming,sourceId:source.id,sourceName:source.name}:null,
    feeders:columns.map(({feeder,middle,end,number})=>({...feeder,number,
      middleId:middle.id,middleName:middle.name,endId:end.id,endName:end.name}))
  }));
  return {directory:result,plan:{...plan,sections:resolved,tieId},issues};
}
