import {validId,validVersion} from '../equipment/model.mjs';
import {auditStation} from './station-audit.mjs';
import {auditEquipment,loadAuditPoints} from './equipment-audit.mjs';
import {collectorReadiness,elementReferences} from './collector.mjs';
import {resolveComposition} from './scene-composition.mjs';
import {primaryIssues} from './primary-references.mjs';
import {assertGraphUnchanged} from './graph-versions.mjs';

const positive=v=>validVersion(v) && v!=='0';
function validPublication(proof) {
  return validId(proof?.projectId) && validId(proof.revisionId) && positive(proof.projectRowVersion) &&
    positive(proof.revisionRowVersion) && (proof.activeRevisionId==='' || validId(proof.activeRevisionId)) &&
    proof.activeRevisionId!==proof.revisionId;
}

export function graphPublicationIdentity(snapshot) {
  const {version,activeRevisionId,projectId,projectRowVersion}=snapshot;
  const proof={projectId,projectRowVersion,activeRevisionId:activeRevisionId===null?'':activeRevisionId,
    revisionId:version?.revisionId,revisionRowVersion:version?.revisionRowVersion};
  if (!validPublication(proof) || activeRevisionId==='' || version.status!=='draft' || version.basedOnRevisionId!==activeRevisionId)
    throw Error('仅当前生效基线的工程草稿可以发布。');
  return proof;
}

export function verifyGraphPublication(proof,impact) {
  if (!validPublication(proof) || !impact || ['projectId','projectRowVersion','revisionId','revisionRowVersion','activeRevisionId']
    .some(k=>proof[k]!==impact[k]))
    throw Error('草稿或生效版本已变化，请重新执行图模发布校验。');
}

const discrete=new Set(['single_point','double_point','enumeration']);
const numeric=new Set(['analog','counter']);
const slotCodes=new Set(['pending','requiredSlot','unavailablePoint','slotType','slotUnit','noSource','multipleSources']);

// Include drawings without equipment and catalogue members absent from every drawing.
export async function auditGraphSnapshot(snapshot,points,signal) {
  const proof=graphPublicationIdentity(snapshot), {projectId,revisionId,revisionRowVersion}=proof;
  const directory=snapshot.directory || {projectId,stations:[],areas:[],equipment:[]};
  const records=snapshot.screens.map(r=>({...r,revisionId,revisionRowVersion}));
  return {proof,...await auditGraphRecords(records,directory,points,signal)};
}

// The electrical simulator shares the graph checks but cannot mint a publication identity.
export async function auditGraphRecords(records,directory,points,signal) {
  const {projectId}=directory;
  const sheets=new Map(records.map(r=>[r.screenId,r]));
  const owners=new Map(directory.equipment.map(d=>[d.equipmentId,d]));
  const stationIds=new Set(directory.stations.map(s=>s.stationId));
  const issues=[],seen=new Set(),stations=[],drawn=new Set();
  function add(issue) {
    const key=JSON.stringify(slotCodes.has(issue.code) ? [issue.code,issue.equipmentId,issue.slotId] :
      [issue.code,issue.screenId,issue.elementId,issue.equipmentId,issue.nodeId,issue.message]);
    if (!seen.has(key)) {seen.add(key);issues.push(issue);}
  }
  const lookup={get:async id=>{
    if (!sheets.has(id)) throw Error('未找到关联画面 '+id);
    return sheets.get(id);
  }};
  for (const r of records) {
    signal?.throwIfAborted();
    const {scene,screenId}=r;
    const error=(code,message,elementId)=>add({code,message,elementId,screenId,severity:'error'});
    if (scene.cadBackground?.stationId && !stationIds.has(scene.cadBackground.stationId))
      error('station','底图引用的站点不存在。');
    for (const e of scene.elements) {
      if (e.equipmentId) {
        drawn.add(e.equipmentId);
        if (!owners.has(e.equipmentId)) error('device','设备 '+e.equipmentId+' 不在当前目录中。',e.id);
      }
      if (e.linkScreenId && !sheets.has(e.linkScreenId)) error('link','关联画面 '+e.linkScreenId+' 不存在。',e.id);
      for (const binding of [e.binding,...Object.values(e.statusBindings||{})]) {
        if (!binding) continue;
        const point=points.get(binding.pointId);
        if (!point || !point.nodes.includes(binding.nodeId))
          error('source','无法确认绑定点 '+binding.pointId+' 的采集来源 '+binding.nodeId+'。',e.id);
        else if (binding.property==='state' && !discrete.has(point.type) ||
            binding===e.binding && (e.electrical?.role==='source' || e.panel?.type==='history' || scene.collector && binding.property==='value') && !numeric.has(point.type))
          error('type','点位 '+binding.pointId+' 的类型与图元不匹配。',e.id);
      }
    }
    // The server resolves switch meanings from the logical point. A saved
    // scene may legitimately have empty or older display mappings.
    for (const message of collectorReadiness(scene,{serverChecksMappings:true})) error('collector',message);
    if (!scene.collector) {
      try {await resolveComposition(r,lookup,{signal});}
      catch (e) {signal?.throwIfAborted();error('composition',e.message);}
    }
  }
  const modelStations=new Set([...directory.equipment,...(directory.primaryWiring?.nodes||[])].map(d=>d.stationId));
  for (const station of directory.stations) {
    signal?.throwIfAborted();
    const id=station.stationId;
    const relevant=modelStations.has(id) || records.some(r=>r.scene.cadBackground?.stationId===id);
    const result=auditStation(relevant?records:[],directory,id,{points});
    stations.push({stationId:id,name:station.name,coverage:result.coverage,screenIds:result.screenIds});
    for (const i of result.issues) add({...i,stationId:id});
  }
  // Orphans in a multi-station project have no station to attach a finding to.
  const invalid=new Set(issues.filter(i=>i.code==='primaryMismatch').map(i=>i.screenId+'/'+i.elementId));
  for (const r of records) for (const i of primaryIssues(r.scene,directory))
    if (i.severity==='error' && !invalid.has(r.screenId+'/'+i.elementId)) add({...i,screenId:r.screenId});
  const unseen=new Set(directory.equipment.filter(d=>!drawn.has(d.equipmentId)).map(d=>d.equipmentId));
  if (unseen.size) {
    const review=auditEquipment({projectId,elements:[]},directory,points,unseen);
    for (const i of review.issues) if (i.severity!=='info') {
      const device=owners.get(i.equipmentId);
      add({...i,stationId:device.stationId,message:device.name+' · '+i.message});
    }
  }
  issues.sort((a,b)=>Number(b.severity==='error')-Number(a.severity==='error'));
  const errors=issues.filter(i=>i.severity==='error').length;
  return {stations,issues,errors,warnings:issues.length-errors,screenCount:records.length,pointCount:points.size};
}

export async function preflightGraph({snapshot,client,screens,signal}) {
  const page=graphPublicationIdentity(snapshot);
  const ids=new Set(snapshot.directory?.equipment.flatMap(d=>d.pointBindings.map(b=>b.pointId))||[]);
  for (const {scene} of snapshot.screens) for (const r of elementReferences(scene.elements)) ids.add(r.pointId);
  const points=await loadAuditPoints(screens,page,ids,signal,ids.size+256);
  const report=await auditGraphSnapshot(snapshot,points,signal);
  const checked=await client.get(page.revisionId,signal,true);
  signal.throwIfAborted();
  assertGraphUnchanged(snapshot,checked);
  if (!checked.publicationCheck.ready) {
    report.issues.unshift({code:'publication',severity:'error',message:checked.publicationCheck.message});
    report.errors++;
  }
  return report;
}
