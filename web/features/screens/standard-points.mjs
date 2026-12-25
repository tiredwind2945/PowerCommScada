import {loadAuditPoints} from './equipment-audit.mjs';
import {matchStandardPoints} from './standard-matching.mjs';
import {placeStandardMeasurements} from './standard-measurements.mjs';
import {pointSignature} from './standard-point-review.mjs';

export const pointScopes={feeder:'出线断路器',isolator:'出线隔离开关',incoming:'进线',tie:'分段 / 母联 / 桥'};
export const pointRoles={position:'开关位置',current:'电流',power:'有功',reactive:'无功',voltage:'电压'};
export const pointStatuses={kept:'已保留',unique:'唯一匹配',choose:'需确认',missing:'缺项',conflict:'冲突',selected:'已选用'};

export function pointTargets(result) {
  if (result.sheets) return result.sheets.flatMap(sheet=>pointTargets(sheet).map(t=>({
    ...t,title:sheet.number+' 图 · '+t.title,sheet:sheet.scene,requested:result.requirements.get(t.equipmentId)
  })));
  const included=new Set(result.connections.map(c=>c.id));
  const symbols=new Map(result.scene.elements.filter(e=>e.primaryRef?.role==='device').map(e=>[e.equipmentId,e]));
  const targets=[];
  function add(equipmentId,scope,title) {
    if (!included.has(equipmentId)) return;
    const symbol=symbols.get(equipmentId);
    if (!symbol) throw Error(title+' 的一次设备尚未上图。');
    targets.push({equipmentId,scope,title,symbol});
  }
  result.plan.sections.forEach((s,i)=>{
    const dual=result.plan.templateId==='double';
    const prefix=!dual && result.plan.sections.length>1?(i?'Ⅱ段':'Ⅰ段')+' · ':'';
    if (s.incoming) add(s.incoming.equipmentId,'incoming',dual?(i?'Ⅱ母':'Ⅰ母')+'进线':prefix+'进线');
    for (const f of s.feeders) {
      add(f.breakerId,'feeder',prefix+f.number+' 回');
      add(f.isolatorId,'isolator',prefix+f.number+(f.selectorBId?' 回Ⅰ母隔离':' 回隔离'));
      if (f.selectorBId) add(f.selectorBId,'isolator',prefix+f.number+' 回Ⅱ母隔离');
      if (f.lineIsolatorId) add(f.lineIsolatorId,'isolator',prefix+f.number+' 回线路隔离');
    }
  });
  if (result.plan.tieId) add(result.plan.tieId,'tie',result.plan.templateId?.endsWith('Bridge')?'桥断路器':
    result.plan.templateId==='double'?'母联':'分段');
  return targets;
}

export function pointDefaults(targets) {
  const available=new Set(targets.map(t=>t.scope));
  const first=Object.keys(pointScopes).find(k=>available.has(k));
  return {scopes:new Set([first]),roles:new Set(['position','current','power']),choices:new Map()};
}

export function pointRequests(targets,{scopes,roles,templateOnly}) {
  const requests=[];
  for (const target of targets) if (scopes.has(target.scope)) {
    for (const role of Object.keys(pointRoles)) {
      if (templateOnly && !target.requested?.has(role) || !roles.has(role) || target.scope==='isolator' && role!=='position') continue;
      requests.push({...target,role,key:target.equipmentId+'/'+role});
    }
  }
  return requests;
}

// The equipment directory is bounded. Only request IDs referenced by the
// confirmed devices (and their existing display bindings) in this diagram.
export function readSchemePoints(screens,page,result,signal) {
  const ids=new Set(result.connections.map(c=>c.id));
  const needed=new Set();
  for (const d of result.candidate.equipment) if (ids.has(d.equipmentId))
    for (const b of d.pointBindings) needed.add(b.pointId);
  for (const e of result.scene.elements) if (ids.has(e.equipmentId) && e.binding)
    needed.add(e.binding.pointId);
  return loadAuditPoints(screens,page,needed,signal,needed.size+256);
}

export function schemeMatches(result,stationId,targets,config,points) {
  const {choices}=config;
  const requests=pointRequests(targets,config);
  if (result.scheme || result.schemes) {
    const slots=new Map();
    for (const b of result.scheme?.bays || result.schemes.flatMap(s=>s.bays)) for (const d of b.devices)
      for (const s of d.slots || []) slots.set(d.equipmentId+'/'+s.role,s.slotId);
    for (const r of requests) r.schemeSlot=slots.get(r.key);
  }
  return matchStandardPoints({scene:result.scene,directory:result.candidate,stationId,points,requests,choices,
    excludedPoints:result.excludedPoints});
}

export function selectPoint(option,settings={}) {
  const {slotId,pointId,nodeId}=option;
  return {slotId,pointId,nodeId,...settings};
}

// Store the exact slot/point/source choice, never a row index. A filter is
// only a view. Toggling off a role or equipment scope retires those choices.
export function restrictChoices(targets,config) {
  const enabled=new Set(pointRequests(targets,config).map(r=>r.key));
  return {...config,choices:new Map([...config.choices].filter(([key])=>enabled.has(key)))};
}

export function bulkPointChoices(rows,choices,polarity) {
  const next=new Map(choices);
  for (const row of rows) {
    if (choices.has(row.key) || row.options.length!==1) continue;
    if (!polarity && row.status==='unique' && row.role!=='position')
      next.set(row.key,selectPoint(row.options[0]));
    if (row.autoPolarity && (polarity==='normal' || polarity==='inverse'))
      next.set(row.key,selectPoint(row.options[0],{polarity}));
  }
  return next;
}

export function withStandardPoints(result,stationId,config,points,layers) {
  const rows=schemeMatches(result,stationId,pointTargets(result),config,points);
  const selected=rows.filter(r=>r.status==='selected' && r.assignment);
  if (selected.length!==config.choices.size)
    throw Error('已选测点还有来源、单位或分合语义未确认，请核对或取消该项。');
  const review=new Map(),assignments=selected.map(row=>{
    const {binding}=row.assignment;
    const point=points.get(binding.pointId);
    if (!point?.nodes.includes(binding.nodeId)) throw Error('所选测点来源已失效，请重新匹配。');
    review.set(binding.pointId,pointSignature(point));
    return row.assignment;
  });
  let placed={scene:result.scene,changes:[],issues:[]};
  if (assignments.length && result.sheets) {
    const byDevice=new Map();
    for (const a of assignments) {
      if (!byDevice.has(a.equipmentId)) byDevice.set(a.equipmentId,[]);
      byDevice.get(a.equipmentId).push(a);
    }
    placed.sheets=result.sheets.map(sheet=>{
      const items=sheet.connections.flatMap(c=>byDevice.get(c.id) || []);
      if (!items.length) return sheet;
      const output=placeStandardMeasurements(sheet.scene,sheet.plan,items);
      placed.changes.push(...output.changes);
      placed.issues.push(...output.issues.map(message=>sheet.scene.name+' · '+message));
      return {...sheet,scene:output.scene};
    });
    placed.scene={...result.scene,elements:placed.sheets.flatMap(s=>s.scene.elements)};
  } else if (assignments.length) placed=placeStandardMeasurements(result.scene,result.plan,assignments,{layers});
  const positions=selected.filter(row=>row.role==='position').length;
  const kept=rows.filter(row=>row.status==='kept').length;
  const outstanding=rows.length-selected.length-kept;
  const issues=[...result.issues,...placed.issues];
  if (outstanding) issues.push(outstanding+' 项显示需求未采用，原有绑定不变。');
  const readings=rows.map(row=>{
    const {assignment,role,title,status,reason,equipmentId}=row;
    const element=assignment?placed.scene.elements.find(e=>e.equipmentId===equipmentId &&
      (role==='position'?e.primaryRef?.role==='device':e.kind==='value' && e.bindingSlot?.key===assignment.slotId)):
      placed.scene.elements.find(e=>e.id===row.elementId);
    const binding=assignment?.binding || (status==='kept'?element?.binding:null);
    const details=role==='position'?binding?.states.filter(s=>['open','closed'].includes(s.meaning))
      .map(s=>s.value+(s.meaning==='open'?' 分':' 合')).join('，'):binding?.unit;
    const source=binding?[assignment?.slotId || row.matchedOption?.slotId,binding.pointId,binding.nodeId,details]
      .filter(Boolean).join(' · '):reason;
    return {action:pointStatuses[status],elementId:element?.id || row.elementId || row.symbol.id,
      detail:title+' · '+pointRoles[role],source,warning:status==='conflict' || status==='missing'};
  });
  return {...result,...placed,changes:[...result.changes,...placed.changes],issues,
    changed:result.changed || !!placed.changes.length,pointReview:review,
    measurements:{config,readings,positions,values:selected.length-positions,kept,outstanding}};
}
