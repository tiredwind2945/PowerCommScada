import {primaryKinds} from '../equipment/primary-wiring.mjs';
import {validateDirectory} from '../equipment/model.mjs';
import {semanticEqual} from './common-selection-value.mjs';
import {recognizeStandard,compileStandard} from './standard-schemes.mjs';
import {standardColumnLimit} from './standard-layout.mjs';
import {planStandardUpdate} from './standard-update.mjs';

export const sectionLabel=i=>i?'Ⅱ段':'Ⅰ段';
export const allFeeders=plan=>plan.sections.flatMap(s=>s.feeders);
export const usedEquipment=plan=>[
  ...(plan.sections.length===2?[plan.tieId]:[]),
  ...plan.sections.flatMap(s=>[
    ...(s.incoming?[s.incoming.equipmentId]:[]),
    ...s.feeders.flatMap(f=>[f.isolatorId,f.breakerId])
  ])
];

export function rolesForStation(directory,stationId) {
  const modeled=new Map(directory.primaryWiring?.devices.map(d=>[d.equipmentId,d.kind]));
  const equipment=directory.equipment.filter(eq=>eq.stationId===stationId);
  const label=new Map(equipment.map(eq=>[eq.equipmentId,[eq.code,eq.name].filter(Boolean).join(' · ')]));
  const repeated=new Set(),seen=new Set();
  for (const title of label.values()) {
    if (seen.has(title)) repeated.add(title);
    seen.add(title);
  }
  for (const [id,title] of label) if (repeated.has(title)) label.set(id,title+' · '+id);
  const choices=kind=>equipment.filter(eq=>{
    const type=modeled.get(eq.equipmentId) || eq.category;
    return !Object.hasOwn(primaryKinds,type) || type===kind;
  }).map(eq=>eq.equipmentId);
  return {label,breaker:choices('breaker'),disconnector:choices('disconnector'),
    nodes:(directory.primaryWiring?.nodes || []).filter(n=>n.stationId===stationId && n.kind==='junction' && n.voltageV===10000),
    buses:(directory.primaryWiring?.nodes || []).filter(n=>n.stationId===stationId && n.kind==='busbar' && n.voltageV===10000)};
}

const emptyFeeder=()=>({isolatorId:'',breakerId:'',middleId:'',endId:''});
export function newSection(i,split) {
  return {nodeId:'',name:split?sectionLabel(i)+'母线':'母线',spares:0,incoming:{equipmentId:'',sourceId:''},
    feeders:Array.from({length:split?6:4},emptyFeeder)};
}

// Numbers are labels for suggesting catalogue matches. After identification,
// keep each number, device and pair of nodes together even when rows move.
export function numberedPlan(plan,first=plan.first || 101) {
  const taken=new Set(allFeeders(plan).filter(f=>f.number!=null).map(f=>String(f.number)));
  let next=Number(first);
  function number(f) {
    if (f.number!=null) return f;
    let code;
    do {code=String(next++).padStart(String(first).length,'0');} while (taken.has(code));
    taken.add(code);
    return {...f,number:code};
  }
  return {...plan,first,sections:plan.sections.map(s=>({...s,spares:s.spares??0,feeders:s.feeders.map(number)}))};
}

export function initialScheme(directory,stationId) {
  try {
    const found=recognizeStandard(directory,stationId);
    if (found) return {plan:numberedPlan(found,allFeeders(found)[0]?.number || 101),existing:true};
  } catch (e) {
    return {plan:numberedPlan({sections:[newSection(0,false)],tieId:''}),existing:false,notice:e.message};
  }
  const split=directory.equipment.some(eq=>eq.stationId===stationId && eq.code?.toUpperCase()==='SEC');
  return {plan:numberedPlan({sections:Array.from({length:split?2:1},(_,i)=>newSection(i,split)),tieId:''}),existing:false};
}

export function resizeFeeders(plan,index,count) {
  const sections=plan.sections.map((s,i)=>i!==index?s:{...s,
    feeders:Array.from({length:count},(_,j)=>s.feeders[j] || emptyFeeder())});
  return numberNewFeeders({...plan,sections});
}

export function numberNewFeeders(plan) {
  const auto=allFeeders(plan).every(f=>!f.breakerId && !f.isolatorId && !f.edited);
  return numberedPlan(auto?{...plan,sections:plan.sections.map(s=>({...s,
    feeders:s.feeders.map(f=>({...f,number:undefined}))}))}:plan);
}

export function roleStatus(plan) {
  const roles=usedEquipment(plan),counts=new Map();
  for (const id of roles) if (id) counts.set(id,(counts.get(id)||0)+1);
  const missing=roles.filter(id=>!id).length;
  const duplicates=new Set([...counts].filter(([,count])=>count>1).map(([id])=>id));
  const slots=plan.sections.reduce((n,s)=>n+Math.max(1,s.feeders.length+s.spares),0);
  const limit=standardColumnLimit(plan.sections.length);
  const error=slots>limit?'出线和预留位置共 '+slots+' 列，超过 '+limit+' 列，请减少预留或拆图。':
    !roles.length?'请至少配置一台设备。':
    duplicates.size?'有 '+duplicates.size+' 台设备被重复选择，请核对标出的设备。':
    missing?'尚有 '+missing+' 个设备角色待选择。':'';
  return {total:roles.length,missing,duplicates,error};
}

export function previewStandard({directory,stationId,scene,layers,plan,mode,feederIds,build}) {
  const {error}=roleStatus(plan);
  if (error) throw Error(error);
  const compiled=compileStandard(directory,stationId,plan);
  const candidate=compiled.directory;
  const invalid=validateDirectory(candidate)[0];
  if (invalid) throw Error(invalid);
  const joint=!semanticEqual(candidate,directory);
  if (joint && (!build || mode==='local')) throw Error('当前范围包含新接线，请选择按方案补建接线，并先完整生成间隔。');
  const output=planStandardUpdate(scene,candidate,stationId,compiled.plan,{layers,mode,feederIds});
  const localIds=mode==='local' && new Set(allFeeders(compiled.plan).filter(f=>feederIds.has(f.breakerId)).flatMap(f=>[f.isolatorId,f.breakerId]));
  const ids=usedEquipment(compiled.plan).filter(id=>!localIds || localIds.has(id));
  const connections=connectionRows(directory,candidate,stationId,output.scene,ids);
  return {...output,plan:compiled.plan,candidate,connections,joint,issues:[...compiled.issues,...output.issues],
    changed:!semanticEqual(scene,output.scene)};
}

export function connectionRows(directory,candidate,stationId,scene,ids) {
  const before=new Map(directory.primaryWiring?.devices.map(d=>[d.equipmentId,d]));
  const after=new Map(candidate.primaryWiring.devices.map(d=>[d.equipmentId,d]));
  const nodes=new Map(),names=new Set(),duplicates=new Set();
  for (const node of candidate.primaryWiring.nodes) if (node.stationId===stationId) {
    if (names.has(node.name)) duplicates.add(node.name);
    names.add(node.name);
  }
  for (const n of candidate.primaryWiring.nodes) nodes.set(n.nodeId,duplicates.has(n.name)?n.name+' · '+n.nodeId:n.name);
  const symbols=new Map(scene.elements.filter(e=>e.primaryRef?.role==='device').map(e=>[e.equipmentId,e.id]));
  return ids.map(id=>{
    const old=before.get(id),device=after.get(id);
    const terminals=[...device.terminals].sort((a,b)=>a.number-b.number);
    const changed=terminals.some(t=>old?.terminals.find(p=>p.terminalId===t.terminalId)?.nodeId!==t.nodeId);
    return {id,elementId:symbols.get(id),changed,detail:terminals.map(t=>'T'+t.number+'　'+nodes.get(t.nodeId)).join('　 ·　')};
  });
}
