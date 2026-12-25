import {validId} from '../equipment/model.mjs';
import {projectTemplateRoles} from '../equipment/project-templates.mjs';
import {standardMeasurementRole} from './standard-markers.mjs';
import {twoTerminalSwitches} from './state-config.mjs';

// Only a slot on this device can introduce a point. Neither the point's name
// nor a bay's column, screen position or similar-looking ID supplies identity.
const definitions={
  position:{names:['位置','开关位置','分合位置','分合闸位置','位置信号','断路器位置','隔离开关位置','开关状态','开关双点','开关单点','开关分合位','分合位','pos','switchPosition','contactPosition'],units:['']},
  current:{names:['电流','运行电流','出线电流','进线电流','负荷电流','I','amps'],units:['mA','A','kA']},
  power:{names:['有功','有功功率','P','activePower','active_power','active-power'],units:['W','kW','MW','GW']},
  reactive:{names:['无功','无功功率','Q','reactivePower','reactive_power','reactive-power'],units:['var','kvar','Mvar','Var','kVar','MVar','VAr','kVAr','MVAr','VAR','kVAR','MVAR']},
  voltage:{names:['电压','母线电压','线电压','出线电压','进线电压','U'],units:['mV','V','kV']}
};
const normalize=text=>text.normalize('NFKC').trim().toLowerCase();
const names=new Map(Object.entries(definitions).flatMap(([role,rule])=>
  [role,...rule.names].map(name=>[normalize(name),role])));
const roleFor=text=>typeof text==='string'?names.get(normalize(text)):undefined;
const phases=new Map();
for (const [role,symbol,label,letters] of [['current','i','电流',['a','b','c']],['voltage','u','电压',['a','b','c','ab','bc','ca']]]) {
  phases.set('相'+label,role);
  for (const phase of letters)
    for (const spelling of [symbol+phase,phase+'相'+label,label+phase,phase+label]) phases.set(spelling,role);
}
const contacts=['single_point','double_point','enumeration'];
const propertyFor=role=>role==='position'?'state':'value';
const sameOption=(a,b)=>a.slotId===b.slotId && a.pointId===b.pointId && a.nodeId===b.nodeId;
const codes={single_point:['0','1'],double_point:['off','on']};

function slotsFor(device,directory) {
  const pinned=new Map(),phasesById=new Set();
  const roles=[...(device.cardTemplate?.roles || []),...projectTemplateRoles(device,directory)];
  for (const {roleId,slotId} of roles) {
    if (!pinned.has(slotId)) pinned.set(slotId,new Set());
    const phase=phases.get(normalize(roleId));
    if (phase) phasesById.add(slotId);
    pinned.get(slotId).add(phase || roleFor(roleId));
  }
  const bindings=new Map(device.pointBindings.map(b=>[b.slotId,b.pointId]));
  return device.slots.map(slot=>{
    const tokens=[slot.slotId,slot.name].map(normalize);
    const phaseRoles=tokens.map(t=>phases.get(t.replaceAll(' ',''))).filter(Boolean);
    const labels=tokens.map(roleFor).filter(Boolean);
    // Unrelated pinned roles (trip, local control, etc.) must never be
    // reinterpreted as switch position by their current display name.
    const roles=pinned.get(slot.slotId) || new Set(labels.concat(phaseRoles));
    return {slot,roles,phase:!!phaseRoles.length || phasesById.has(slot.slotId),pointId:bindings.get(slot.slotId)};
  });
}

function optionsFor({slot,roles,pointId},role,points,options,excludedPoints) {
  const missing=reason=>({reason,status:'missing'}),conflict=reason=>({reason,status:'conflict'});
  if (roles.size!==1) return conflict('槽标识与名称的用途冲突');
  if (!pointId) return missing('设备槽尚未绑定逻辑点');
  if (excludedPoints?.has(pointId)) return conflict('该点同时被其他站设备引用，不能按站型自动复用');
  const point=points.get(pointId);
  if (!point || point.pointId!==pointId) return missing('逻辑点不存在或无读取权限');
  if (!slot.allowedPointTypes.includes(point.type) ||
      (role==='position'?!contacts.includes(point.type):point.type!=='analog'))
    return conflict(role==='position'?'槽与状态点类型不符':'槽与模拟量类型不符');
  if (slot.unit!==point.unit || !definitions[role].units.includes(point.unit))
    return conflict('槽、角色与点位单位不符');
  if (!point.nodes?.length) return missing('未配置可用采集来源');
  if (!Array.isArray(point.nodes) || !point.nodes.every(validId) || new Set(point.nodes).size!==point.nodes.length)
    return conflict('采集来源无效或重复');
  for (const nodeId of point.nodes) options.push({slotId:slot.slotId,pointId,nodeId,type:point.type,unit:point.unit,
    slotName:slot.name,pointName:point.name,label:slot.name+' ('+slot.slotId+') · '+point.name+' · '+pointId+' / '+nodeId});
  return '';
}

const validCode=value=>typeof value==='string' && !!value.trim() && value.length<=128 && !/\p{Cc}/u.test(value);
function statesFor(type,choice) {
  let open,closed;
  if (type==='enumeration') {
    ({open,closed}=choice);
    if (!validCode(open) || !validCode(closed) || open===closed) return;
  } else {
    if (!['normal','inverse'].includes(choice.polarity)) return;
    [open,closed]=codes[type];
    if (choice.polarity==='inverse') [closed,open]=[open,closed];
  }
  return [{value:open,label:'分',color:'#16803c',meaning:'open'},
          {value:closed,label:'合',color:'#c62828',meaning:'closed'}];
}

// Preserve explicitly configured polarity, including hand-authored 0/1
// aliases. Intermediate and invalid double-point codes are never contacts.
function contactMap(states,type) {
  const pairs=new Map();
  for (const {value,meaning} of states || []) {
    const code=type==='single_point' && ['true','false'].includes(value)?(value==='true'?'1':'0'):value;
    if (!['open','closed'].includes(meaning)) {
      if (codes[type]?.includes(code)) return;
      continue;
    }
    if (!validCode(code) || (codes[type] && !codes[type].includes(code)) || pairs.has(code)) return;
    pairs.set(code,meaning);
  }
  if (new Set(pairs.values()).size===2) return pairs;
}

// A logical point can be referenced from more than one equipment slot.
// Explicitly picking each source still cannot assign opposite meanings to
// the same state. Check against unselected switches already on the sheet.
function checkContacts(rows,scene,points) {
  const meanings=new Map(),conflicts=new Set();
  function check({pointId,states}) {
    const type=points.get(pointId)?.type;
    if (!contacts.includes(type)) return;
    const pairs=contactMap(states,type);
    if (!pairs) {conflicts.add(pointId);return;}
    const prior=meanings.get(pointId);
    if (prior && (pairs.size!==prior.size || [...pairs].some(([code,value])=>prior.get(code)!==value)))
      conflicts.add(pointId);
    meanings.set(pointId,pairs);
  }
  for (const e of scene.elements)
    if (twoTerminalSwitches.includes(e.kind) && e.binding?.property==='state') check(e.binding);
  for (const row of rows) if (row.role==='position' && row.assignment) check(row.assignment.binding);
  return rows.map(row=>{
    const pointId=row.assignment?.binding.pointId || row.matchedOption?.pointId;
    if (row.role!=='position' || !conflicts.has(pointId)) return row;
    const {assignment,matchedOption,...rest}=row;
    return {...rest,status:'conflict',reason:'共用测点的分合含义冲突或未明确'};
  });
}

function existingValue(e,role,slots) {
  if (role==='position') return e.primaryRef?.role==='device' && (e.binding || e.bindingSlot);
  if (e.kind!=='value') return false;
  if (standardMeasurementRole(e)===role || e.groupId?.startsWith('std-'+role+'-')) return true;
  const key=e.bindingSlot?.key || e.modelRef?.slotId;
  return slots.some(s=>s.slot.slotId===key || s.pointId && s.pointId===e.binding?.pointId);
}

function inspectExisting(e,row) {
  const {role,options}=row, marker=standardMeasurementRole(e);
  const slotId=e.bindingSlot?.key || e.modelRef?.slotId;
  const issue=reason=>({...row,status:'conflict',elementId:e.id,reason});
  if (!e.binding) return issue('图上已有未绑定的显示槽，请先核对原图');
  if (marker && marker!==role || e.binding.property!==propertyFor(role) ||
      e.bindingSlot && e.bindingSlot.property!==e.binding.property)
    return issue('已有显示与槽角色不符，请先核对原图');
  const matches=options.filter(o=>(!slotId || o.slotId===slotId) && o.pointId===e.binding.pointId && o.nodeId===e.binding.nodeId);
  if (matches.length!==1) return issue('已有绑定与设备槽、授权点或采集来源不符');
  const option=matches[0];
  if (e.binding.unit!==option.unit || e.bindingSlot && e.bindingSlot.unit!==option.unit)
    return issue('已有绑定与测点单位不符');
  if (role==='position' && !contactMap(e.binding.states,option.type))
    return issue('已有开关绑定的分合含义不明确，请核对原图');
  return {...row,status:'kept',matchedOption:option,elementId:e.id,reason:'保留 '+option.pointId+' / '+option.nodeId};
}

function propose(row,choice,slots,shared,errors) {
  const {role,equipmentId,options}=row;
  const option=choice?options.find(o=>sameOption(o,choice)):options[0];
  if (!option) return {...row,status:'conflict',reason:'所选槽、逻辑点或来源已变化，请重新选择'};
  const {slotId,pointId,nodeId,type,unit}=option;
  const choose=reason=>({...row,status:'choose',reason});
  if (!choice) {
    if (slots.length>1) return choose('有多个同类设备槽，'+(errors.length?errors[0].reason+'，':'')+'请指定槽和来源');
    if (slots[0].phase) return choose('请确认相别并选择对应测点');
    if (options.length>1) return choose('有多个采集来源，请指定节点');
    if (shared.has(pointId)) return choose('多个设备或槽引用此点，请核对后选择');
  }
  const states=role==='position'?statesFor(type,choice || {}):[];
  if (!states) {
    if (type==='enumeration') return choose('请填写两个不同的分位码和合位码');
    return {...choose('请明确分合极性'),autoPolarity:!choice};
  }
  const binding={pointId,nodeId,unit,states,property:propertyFor(role),decimals:states.length?0:2};
  return {...row,status:choice?'selected':'unique',reason:choice?'已指定槽与来源':'唯一匹配',
    assignment:{equipmentId,role,slotId,binding}};
}

export function matchStandardPoints({scene,directory,stationId,points,requests,choices=new Map(),excludedPoints}) {
  if (scene.projectId!==directory.projectId || scene.collector) throw Error('请选择同一工程的普通画面。');
  const devices=new Map(),used=new Set(),shared=new Set(),members=new Map(),slotsById=new Map();
  for (const device of directory.equipment) {
    devices.set(device.equipmentId,device);
    for (const {pointId} of device.pointBindings) {
      if (used.has(pointId)) shared.add(pointId);
      used.add(pointId);
    }
  }
  for (const e of scene.elements) {
    if (e.binding) shared.add(e.binding.pointId);
    if (!e.equipmentId) continue;
    if (!members.has(e.equipmentId)) members.set(e.equipmentId,[]);
    members.get(e.equipmentId).push(e);
  }
  const rows=requests.map(request=>{
    const {key,equipmentId,role}=request;
    const device=devices.get(equipmentId),elements=members.get(equipmentId) || [];
    const symbols=elements.filter(e=>e.primaryRef?.role==='device');
    const options=[];
    const row={...request,options,autoPolarity:false,elementId:symbols[0]?.id};
    if (!device || device.stationId!==(stationId ?? request.stationId) || request.stationId && request.stationId!==device.stationId)
      return {...row,status:'conflict',reason:'设备不属于当前站点'};
    if (symbols.length!==1 || !(role==='position'?['breaker','disconnector']:['breaker']).includes(symbols[0].kind)
        || !Object.hasOwn(definitions,role))
      return {...row,status:'conflict',reason:'方案设备图元或角色不明确'};
    if (!slotsById.has(equipmentId)) slotsById.set(equipmentId,slotsFor(device,directory));
    const candidates=slotsById.get(equipmentId).filter(s=>s.roles.has(role));
    // A saved role can disambiguate slots, never a source or polarity.
    // Inspect all existing symbols before deciding the diagram lacks a value.
    const slots=request.schemeSlot?candidates.filter(s=>s.slot.slotId===request.schemeSlot):candidates;
    if (!slots.length && request.schemeSlot)
      return {...row,status:'conflict',reason:'方案已确认的设备槽 '+request.schemeSlot+' 用途已变化，请核对原有设备槽'};
    const errors=slots.map(s=>optionsFor(s,role,points,options,excludedPoints)).filter(Boolean);
    const existing=elements.filter(e=>existingValue(e,role,candidates));
    if (existing.length>1) return {...row,status:'conflict',reason:'图上有多个同类显示，请核对原有绑定'};
    if (existing.length===1) return inspectExisting(existing[0],row);
    const orphan=elements.find(e=>e.kind==='text' && e.groupId?.startsWith('std-'+role+'-'));
    if (orphan) return {...row,elementId:orphan.id,status:'conflict',reason:'原量测只保留了标签，请先核对原图'};
    if (!options.length && !choices.has(key)) return {...row,status:'missing',reason:'设备未定义对应角色的槽',
      ...(errors.find(e=>e.status==='conflict') || errors[0])};
    return propose(row,choices.get(key),slots,shared,errors);
  });
  return checkContacts(rows,scene,points);
}
