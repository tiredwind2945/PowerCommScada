import {newStableId} from '../equipment/model.mjs';
import {primaryKinds,primaryWiringErrors} from '../equipment/primary-wiring.mjs';
import {semanticEqual} from './common-selection-value.mjs';
import {assignSchemeRoles,compileScheme} from './scheme-compiler.mjs';
import {atStation,bayTitle,schemeDevices,schemeDrift,schemeNodes,schemeTitles} from './scheme-versions.mjs';

const fail=message=>{throw Error(message);};
const integer=(n,from,to)=>Number.isInteger(n) && n>=from && n<=to;
const list=(v,max,min=0)=>Array.isArray(v) && integer(v.length,min,max);
const fields=(v,...keys)=>v && typeof v==='object' && !Array.isArray(v) &&
  Object.keys(v).length===keys.length && keys.every(k=>Object.hasOwn(v,k));
const normalize=s=>s.trim().normalize('NFC').toLowerCase();
const index=(rows,k)=>new Map(rows.map(r=>[r[k],r]));
const displays=new Set(['position','current','power','reactive','voltage']);
const nodeLabels={bus:'',source:'电源侧',hv:'主变高压侧',low:'低压侧',medium:'中压侧',tap:'一次侧',
  middle:'中间点',end:'线路侧',tail:'出线端'};

function bayName({kind,section,number},templateId) {
  const prefix=(section+1)+' 号';
  const bar=templateId==='single'?'':(section?'Ⅱ':'Ⅰ')+(templateId==='double'?'':'段');
  const titles={bus:bar+'母线',incoming:prefix+'进线',feeder:number,tie:templateId==='double'?'母联':'分段',
    bridge:'桥断路器',transformer:prefix+'主变',pt:prefix+' PT',earth:prefix+'接地支路'};
  if (!Object.hasOwn(titles,kind)) fail('站型模板含有未知间隔类型。');
  return titles[kind];
}

// Only portable requirements survive this boundary. The recipe determines
// all edges. In particular neither a name nor a terminal order is imported.
function readPlans(template) {
  if (!fields(template,'schemaVersion','kind','schemes') || template.schemaVersion!==1 ||
      template.kind!=='stationTemplate' || !list(template.schemes,64,1))
    fail('请选择 v1 站型模板，包含 1～64 个接线方案。');
  const refs=new Map();
  let total=0;
  return template.schemes.map((scheme,s)=>{
    if (!fields(scheme,'templateId','version','bays') || typeof scheme.templateId!=='string' ||
        !Object.hasOwn(schemeTitles,scheme.templateId) || !list(scheme.bays,256,1))
      fail('站型模板的接线方式或间隔列表无效。');
    const {templateId,version}=scheme,owned=new Set();
    const bays=scheme.bays.map((bay,i)=>{
      if (!fields(bay,'kind','section','number','version','spares','nodes','devices') ||
          typeof bay.kind!=='string' || !integer(bay.section,0,1) || !list(bay.nodes,12) || !list(bay.devices,12) ||
          typeof bay.number!=='string' || (bay.kind==='feeder'?!/^\d{1,12}$/.test(bay.number):bay.number!==''))
        fail('站型模板的间隔字段或回路编号无效。');
      const {kind,section,version,spares}=bay,name=bayName(bay,templateId);
      const nodes=bay.nodes.map(n=>{
        if (!fields(n,'role','voltageV','ref') || typeof n.role!=='string' || !Object.hasOwn(nodeLabels,n.role) ||
            !integer(n.voltageV,1,2000000) || !integer(n.ref,1,512) || owned.has(n.ref))
          fail(name+' 的模板接点、额定电压或引用无效。');
        const {role,voltageV,ref}=n;
        const kind=role==='bus'?'busbar':'junction',prior=refs.get(ref);
        if (prior && (prior.kind!==kind || prior.voltageV!==voltageV)) fail('方案间共享的接点类型或电压不一致。');
        owned.add(ref);
        refs.set(ref,{kind,voltageV});
        return {role,kind,nodeId:'ref-'+ref,voltageV,name:[name,nodeLabels[role]].filter(Boolean).join(' ')};
      });
      total+=bay.devices.length;
      if (total>512) fail('站型模板最多支持 512 台一次设备。');
      return {bayId:'bay-'+i,kind,section,version,spares,name,nodes,devices:[]};
    });
    const plan=assignSchemeRoles({schemaVersion:1,templateId,version,bays});
    if (version!==Math.max(...bays.map(b=>b.version))) fail('方案版本与最高间隔版本不一致。');
    const nodes=index(schemeNodes(plan),'nodeId');
    for (const [i,b] of plan.bays.entries()) {
      const expected=scheme.bays[i].devices;
      if (expected.length!==b.devices.length) fail(b.name+' 的设备角色数量不符。');
      for (const device of b.devices) {
        const source=expected.find(d=>d?.role===device.role);
        if (!fields(source,'role','kind','points') || source.kind!==device.kind || !list(source.points,5) ||
            new Set(source.points).size!==source.points.length || source.points.some(role=>!displays.has(role) ||
              !(device.kind==='breaker' || device.kind==='disconnector' && role==='position')))
          fail(b.name+' 的设备类型、角色或量测需求无效。');
        device.points=source.points;
        const volts=device.terminals.map(t=>nodes.get(t.nodeId).voltageV);
        if (volts.some((v,i)=>i && (device.role==='transformer'?v>=volts[i-1]:v!==volts[0])))
          fail(b.name+' 的设备端子电压与方案不符。');
      }
    }
    plan.name=schemeTitles[templateId]+'方案 '+(s+1);
    return plan;
  });
}

export function parseStationTemplate(text) {
  if (typeof text!=='string' || text.length>1048576 || new TextEncoder().encode(text).length>1048576)
    fail('请选择不超过 1 MiB 的站型模板。');
  let template;
  try {template=JSON.parse(text);} catch {fail('站型模板 JSON 解析失败。');}
  readPlans(template);
  return template;
}

export function stationTemplate(directory,stationId,schemes=atStation(directory,stationId)) {
  const error=primaryWiringErrors(directory)[0];
  if (error) fail(error);
  if (!list(schemes,64,1)) fail('请选择本站已保存的标准接线方案。');
  const available=index(atStation(directory,stationId),'instanceId');
  const nodes=index(directory.primaryWiring?.nodes || [],'nodeId');
  const devices=index(directory.primaryWiring?.devices || [],'equipmentId');
  const refs=new Map();
  const result=schemes.map(s=>{
    if (!s || s.stationId!==stationId || !semanticEqual(available.get(s.instanceId),s))
      fail('请选择本站未重复且版本一致的方案。');
    available.delete(s.instanceId);
    const drift=schemeDrift(directory,s);
    if (drift.changes.length || drift.conflict) fail(s.name+' 的端子与方案不一致，请先核对接线差异。');
    // Recheck live equipment kinds and role-to-pin topology against the
    // recipe. A valid directory snapshot alone does not guarantee either.
    compileScheme(directory,s);
    const bays=s.bays.map(b=>({
      kind:b.kind,version:b.version,section:b.section,spares:b.spares,number:b.kind==='feeder'?b.name:'',
      nodes:b.nodes.map(({role,nodeId})=>{
        if (!refs.has(nodeId)) refs.set(nodeId,refs.size+1);
        return {role,voltageV:nodes.get(nodeId).voltageV,ref:refs.get(nodeId)};
      }),
      devices:b.devices.map(d=>({role:d.role,kind:devices.get(d.equipmentId).kind,points:(d.slots || []).map(p=>p.role)}))
    }));
    return {templateId:s.templateId,version:s.version,bays};
  });
  const template={schemaVersion:1,kind:'stationTemplate',schemes:result};
  readPlans(template);
  return template;
}

function resolve(directory,stationId,template,choices) {
  const plans=readPlans(template);
  if (!directory.stations.some(s=>s.stationId===stationId)) fail('请选择有效的目标站。');
  if (!(choices instanceof Map)) fail('设备选择无效。');
  const error=primaryWiringErrors(directory)[0];
  if (error) fail(error);
  const equipment=directory.equipment.filter(d=>d.stationId===stationId);
  const live=index(directory.primaryWiring?.devices || [],'equipmentId');
  const taken=new Set(atStation(directory,stationId).flatMap(schemeDevices).map(d=>d.equipmentId));
  const codes=new Map(),optionsByKind=new Map();
  for (const d of equipment) {
    const code=normalize(d.code);
    if (code) codes.set(code,codes.has(code)?null:d);
  }
  function optionsFor(kind) {
    if (!optionsByKind.has(kind)) optionsByKind.set(kind,equipment.filter(d=>{
      const type=live.get(d.equipmentId)?.kind || d.category;
      return !taken.has(d.equipmentId) && (type===kind || !Object.hasOwn(primaryKinds,type));
    }).map(d=>d.equipmentId));
    return optionsByKind.get(kind);
  }
  const demand=new Map();
  for (const d of plans.flatMap(schemeDevices)) demand.set(d.code,(demand.get(d.code)||0)+1);
  const rows=[],used=new Map(),remaining=new Set(choices.keys());
  const conflict=(row,reason)=>Object.assign(row,{status:'conflict',reason});
  const owners=index(equipment,'equipmentId'),areas=index(directory.areas,'areaId');
  function bayOf(id) {
    let area=areas.get(owners.get(id)?.areaId);
    for (let depth=0;area && depth<8;depth++) {
      if (area.type==='bay') return area.areaId;
      area=areas.get(area.parentAreaId);
    }
  }
  for (const [s,plan] of plans.entries()) for (const [i,bay] of plan.bays.entries()) {
    const selected=[];
    for (const device of bay.devices) {
      const {role,label,kind,code}=device,key=s+'/'+i+'/'+role;
      const options=optionsFor(kind),match=codes.get(normalize(code));
      const row={key,schemeName:plan.name,bayName:bayTitle(bay),label,kind,code,options,
        status:'missing',reason:'目标站没有同编码设备，请手动选择',equipmentId:''};
      rows.push(row);
      if (remaining.delete(key)) {
        const id=choices.get(key);
        if (id==='') row.reason='已取消匹配，请选择目标站设备';
        else if (!options.includes(id)) conflict(row,'设备不属于目标站、类型不符或已有方案占用');
        else Object.assign(row,{equipmentId:id,status:'manual',reason:'已指定目标站设备'});
      } else if (demand.get(code)>1) row.reason='多个方案使用相同建议编码，请逐项选择';
      else if (match===null) row.reason='目标站同编码设备不唯一，请逐项选择';
      else if (match) {
        const actual=live.get(match.equipmentId);
        if (taken.has(match.equipmentId)) row.reason='同编码设备已属于其他方案';
        else if ((actual?.kind || match.category)!==kind) row.reason='同编码设备类型不符或未明确';
        else if (actual?.terminals.some(t=>t.nodeId) && actual.terminals.some(t=>!t.nodeId))
          row.reason='设备已部分接线，请核对后手选';
        else Object.assign(row,{equipmentId:match.equipmentId,status:'auto',
          reason:actual?.terminals.some(t=>t.nodeId)?'已有接线，需核对端子':'同类型且编码唯一'});
      }
      const id=row.equipmentId;
      if (!id) continue;
      if (used.has(id)) {
        conflict(used.get(id),'目标设备重复占用');
        conflict(row,'目标设备重复占用');
      }
      used.set(id,row);
      device.equipmentId=id;
      selected.push(row);
    }
    if (new Set(selected.map(r=>bayOf(r.equipmentId)).filter(Boolean)).size>1)
      for (const row of selected) conflict(row,'同一间隔的设备分属不同间隔区域');
  }
  const missing=rows.filter(r=>r.status==='missing').length,conflicts=rows.filter(r=>r.status==='conflict').length;
  const problem=remaining.size?'站型已变更，请重新分配设备。':conflicts?'有 '+conflicts+' 个设备角色冲突，请逐项核对。':
    missing?'还有 '+missing+' 个设备角色待匹配。':'';
  return {plans,rows,error:problem};
}

export function matchStationTemplate(directory,stationId,template,choices=new Map()) {
  const {rows,error}=resolve(directory,stationId,template,choices);
  return {rows,error};
}

export function compileStationTemplate(directory,stationId,template,choices=new Map()) {
  const {plans,error}=resolve(directory,stationId,template,choices);
  if (error) fail(error);
  const requests=[],issues=[],schemes=[],refs=new Map(),assigned=new Map(),shared=new Set();
  const stationDevices=new Set(plans.flatMap(schemeDevices).map(d=>d.equipmentId));
  for (const {nodeId} of plans.flatMap(schemeNodes)) {
    if (refs.has(nodeId)) shared.add(nodeId);
    else refs.set(nodeId,newStableId('node'));
  }
  function materialize(plan) {
    const bays=plan.bays.map(b=>({...b,bayId:newStableId('bay'),
      nodes:b.nodes.map(n=>({...n,nodeId:refs.get(n.nodeId)})),
      devices:b.devices.map(d=>({...d,terminals:d.terminals.map(t=>({...t,nodeId:refs.get(t.nodeId)}))}))
    }));
    return {...plan,bays,stationId,instanceId:newStableId('scheme')};
  }
  function reconcile(plan,scheme,existing) {
    const mapped=schemeNodes(scheme);
    schemeNodes(plan).forEach(({nodeId:ref},i)=>{
      const {nodeId}=mapped[i];
      if (existing && !existing.has(nodeId)) return;
      if (assigned.has(nodeId) && assigned.get(nodeId)!==ref) fail('目标站现有接线会合并模板中不同的节点，请核对设备选择。');
      assigned.set(nodeId,ref);
      refs.set(ref,nodeId);
    });
  }
  // Resolve shared nodes against any already-wired target first. A fresh
  // HV plan must not allocate a second LV connection merely because it
  // precedes the existing LV plan in the template.
  if (shared.size && directory.primaryWiring) {
    const existing=index(directory.primaryWiring.nodes,'nodeId');
    const wired=new Set(directory.primaryWiring.devices.filter(d=>d.terminals.some(t=>t.nodeId)).map(d=>d.equipmentId));
    for (const plan of plans) {
      if (!schemeNodes(plan).some(n=>shared.has(n.nodeId)) || !schemeDevices(plan).some(d=>wired.has(d.equipmentId))) continue;
      const probe=compileScheme(directory,materialize(plan),{stationDevices});
      reconcile(plan,probe.scheme,existing);
    }
  }
  let candidate=directory;
  for (const plan of plans) {
    const result=compileScheme(candidate,materialize(plan),{stationDevices});
    reconcile(plan,result.scheme);
    for (const d of schemeDevices(plan)) for (const role of d.points) requests.push({equipmentId:d.equipmentId,role});
    candidate=result.directory;
    issues.push(...result.issues.map(message=>plan.name+' · '+message));
    schemes.push(result.scheme);
  }
  return {directory:candidate,schemes,issues,requests};
}
