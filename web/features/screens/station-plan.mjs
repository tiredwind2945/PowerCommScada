import {emptyWiring,stationWiring} from '../equipment/primary-wiring.mjs';
import {validateDirectory} from '../equipment/model.mjs';
import {semanticEqual} from './common-selection-value.mjs';
import {editorLayers,protectedEditError} from './drawing-layers.mjs';
import {ports,reciprocal,voltageLabel} from './electrical-model.mjs';
import {planPrimaryUpdate} from './primary-update.mjs';
import {planPrimarySync} from './primary-sync.mjs';
import {primaryIssues} from './primary-references.mjs';
import {validateScene} from './model.mjs';
import {auditStation} from './station-audit.mjs';
import {assertPointReview} from './standard-point-review.mjs';
import {auditEquipment} from './equipment-audit.mjs';
import {planDrawing,previewDrawing} from './equipment-drawing.mjs';

const index=(rows,key)=>new Map(rows.map(e=>[e[key],e]));
const size=value=>new TextEncoder().encode(JSON.stringify(value)).length;
const pin=(id,tid)=>id+'/'+tid;
const fail=message=>{throw new Error(message);};

// The scope is a view of the station. A partial drawing must not accidentally
// become a duplicate of the entire one-line diagram during batch repair.
function scopeFor(scene,directory,candidate,stationId,fill) {
  const model = stationWiring(candidate,stationId);
  const before = stationWiring(directory,stationId);
  const previous = index(before.devices,'equipmentId');
  const stationDevices = new Set(directory.equipment.concat(candidate.equipment)
    .filter(d=>d.stationId===stationId).map(d=>d.equipmentId));
  const stationNodes = new Set([...before.nodes,...model.nodes].map(n=>n.nodeId));
  const devices=new Set(),nodes=new Set(),leads=new Set(),drawnPins=new Set(),existing=new Set();
  for (const e of scene.elements) {
    const r = e.primaryRef;
    if (!r) continue;
    if (r.role==='lead' && stationDevices.has(e.equipmentId)) {
      leads.add(pin(e.equipmentId,r.terminalId));
      drawnPins.add(pin(e.equipmentId,e.startAnchor?.terminal));
      if (!candidate.primaryWiring?.nodes.some(n=>n.nodeId===r.nodeId)) stationNodes.add(r.nodeId);
    }
  }
  for (const e of scene.elements) {
    const r=e.primaryRef;
    if (r?.role==='device' && stationDevices.has(e.equipmentId)) {
      devices.add(e.equipmentId);existing.add('d/'+e.equipmentId);
    }
    if (r?.role==='node' && (stationNodes.has(r.nodeId) || directory.stations.length===1)) {
      nodes.add(r.nodeId);existing.add('n/'+r.nodeId);
    }
  }
  const visible=model.devices.filter(d=>devices.has(d.equipmentId)).map(d=>({...d,terminals:d.terminals.map(t=>{
    const prior=previous.get(d.equipmentId)?.terminals.find(p=>p.terminalId===t.terminalId);
    const newlyConnected=prior && !prior.nodeId && t.nodeId;
    const replaced=!prior && drawnPins.has(pin(d.equipmentId,t.number));
    if (!fill && !newlyConnected && !replaced && !leads.has(pin(d.equipmentId,t.terminalId))) return {...t,nodeId:''};
    if (t.nodeId) nodes.add(t.nodeId);
    return t;
  })}));
  return {devices,nodes,existing,wiring:{...emptyWiring(),devices:visible,nodes:model.nodes.filter(n=>nodes.has(n.nodeId))}};
}

// A voltage change on a reciprocal pair is allowed only when both ends are
// backed by the same target voltage. Never invent a peer's nominal voltage.
function projectPorts(scene,all,nodes,changes) {
  const replace=new Map();
  for (const e of ports(scene)) {
    const target=nodes.get(e.primaryRef?.nodeId);
    if (!target || target.voltageV===e.electrical.voltageV) continue;
    const peer=all.get(e.linkScreenId), other=peer?.elements.find(p=>p.id===e.electrical.peerId);
    const desired=nodes.get(other?.primaryRef?.nodeId)?.voltageV ?? other?.electrical?.voltageV;
    if (!reciprocal(scene,e,peer,other) || desired!==target.voltageV)
      fail(target.name+' 的对端电压或互指不匹配，请同时核对两张图的跨图接线。');
    replace.set(e.id,{...e,electrical:{...e.electrical,voltageV:desired}});
    changes.push({action:'端口电压',elementId:e.id,detail:target.name+' · '+voltageLabel(e.electrical.voltageV)+' → '+voltageLabel(desired)});
  }
  return replace.size ? {...scene,elements:scene.elements.map(e=>replace.get(e.id)||e)} : scene;
}

function cardUpdates(scene,candidate,stationId,points,layers,changes,warnings) {
  const ids=new Set(candidate.equipment.filter(d=>d.stationId===stationId).map(d=>d.equipmentId));
  const selected=new Set(scene.elements.filter(e=>e.modelRef && ids.has(e.equipmentId)).map(e=>e.equipmentId));
  if (!selected.size) return scene;
  const {slots,issues}=auditEquipment(scene,candidate,points,selected);
  for (const issue of issues) if (['multipleSources','unavailablePoint','noSource','slotType','slotUnit'].includes(issue.code))
    selected.delete(issue.equipmentId);
  const accepted=[];
  for (const change of planDrawing(scene,candidate,selected,slots,{layers})) {
    if (change.confirm || change.blocked) warnings.push('需单图复核 · '+change.detail);
    else {accepted.push(change);changes.push(change);}
  }
  return accepted.length ? previewDrawing(scene,accepted,layers) : scene;
}

export function prepareStation(source,stationId,options={}) {
  const {records,base,points}=source, directory=base.directory;
  const all=index(records.map(r=>r.scene),'screenId');
  const active=options.local, current=all.get(active?.screenId);
  const dirty=!!active && !semanticEqual(current,active);
  const kind=options.kind || 'audit';
  const standard=kind==='standard';
  const pointReview=standard ? options.pointReview : undefined;
  if (pointReview?.size) assertPointReview(pointReview,points);
  // Re-running the general layout on this sheet would discard the reviewed
  // bay order, label positions and bus taps.
  if (standard && (!active || !current || !options.merged || options.merged.screenId!==active.screenId ||
      options.merged.projectId!==directory.projectId || options.merged.collector || current.collector))
    fail('请先保存标准方案对应的普通画面，再重新预览。');
  if (standard && dirty) fail('当前画面与已保存版本不一致，请先保存或重新读取画面。');
  const layers=options.layers || (active && editorLayers(active));
  let candidate=options.candidate || directory, merged=options.merged;
  const blockers=[], proposals=[], errors=[], warnings=[];
  if (active && !current) fail('请先保存当前画面。');
  if (dirty && (kind==='audit' || kind==='model')) {
    // Only the explicit reverse-modelling dialog may adopt manual equipment.
    const equipment=new Map(active.elements.filter(e=>!e.primaryRef).map(e=>[e.id,'']));
    const sync=planPrimarySync(active,current,kind==='model' ? candidate : directory,stationId,{equipment},layers);
    if (sync.unresolved || sync.issues.some(i=>i.blocking) || kind==='model' && sync.modelChanged)
      blockers.push('当前图有未解决的接线差异，请先在“图模同步”中核对。');
    else if (kind==='audit') {
      if (sync.modelChanged) candidate={...directory,primaryWiring:sync.wiring};
      merged=sync.scene;
    }
  }
  const invalid=validateDirectory(candidate)[0];
  if (invalid) fail(invalid);
  const joint=!semanticEqual(directory,candidate);
  const original=auditStation(records,directory,stationId,{points});
  const raw=auditStation(records,directory,stationId,{points,candidate,
    proposed:active ? new Map([[active.screenId,merged||active]]) : new Map()});
  const ids=new Set([...original.screenIds,...raw.screenIds]);
  const nodes=index(stationWiring(candidate,stationId).nodes,'nodeId');
  if (active && kind!=='audit') ids.add(active.screenId);
  if (dirty && !ids.has(active.screenId)) blockers.push('请先保存当前画面的其他编辑，或选择本图所属站点。');
  for (const record of records) {
    const saved=record.scene, id=saved.screenId, isActive=id===active?.screenId;
    if (saved.collector || !ids.has(id)) continue;
    const changes=[], notes=[];
    const state=isActive ? layers : editorLayers(saved);
    try {
      let next=isActive ? merged || active : saved;
      if (standard && isActive) {
        changes.push({action:'标准成图',detail:'使用已核对的间隔布局和端子接线'});
        changes.push(...(options.standardChanges || []));
      } else if (isActive && !semanticEqual(next,saved))
        changes.push({action:'编辑区',detail:'一并保存当前编辑区的未保存变更'});
      if (!isActive || !merged) {
        next=projectPorts(next,all,nodes,changes);
        const full=isActive && kind==='model';
        const view=full ? null : scopeFor(next,directory,candidate,stationId,options.fill);
        if (full || view.devices.size || view.nodes.size) {
          const plan=planPrimaryUpdate(next,candidate,stationId,state,false,view);
          next=plan.scene;
          changes.push(...plan.changes);
          notes.push(...plan.issues.filter(s=>s.includes('手工') || s.includes('归属')));
        }
      }
      if (options.cards!==false && !(standard && isActive)) next=cardUpdates(next,candidate,stationId,points,state,changes,notes);
      const stop=protectedEditError(saved,next,state) || validateScene(next)[0];
      if (stop) fail(stop);
      warnings.push(...notes.map(message=>({screenId:id,message})));
      const changed=!semanticEqual(next,saved);
      if (changed || joint && isActive && ids.has(id)) {
        if (!changed) changes.push({action:'版本',detail:'接线模型已变更，保留本图内容并核对画面版本'});
        proposals.push({scene:next,before:saved,rowVersion:record.rowVersion,changes});
      }
    } catch (e) {
      errors.push({screenId:id,message:e.message});
    }
  }
  if (standard && !proposals.some(p=>p.scene.screenId===active.screenId))
    blockers.push('当前图无法应用标准方案，请检查画面保护和接线差异。');
  if (dirty && errors.some(e=>e.screenId===active.screenId))
    blockers.push('当前画面尚有未解决的编辑冲突。');
  return {source,stationId,original,raw,candidate,joint,proposals,errors,warnings,blockers,
    required:dirty || standard ? active.screenId : '',standard,pointReview};
}

export function selectStation(prepared,selected) {
  const {source,stationId,candidate,joint,required}=prepared;
  const {records,base,points}=source;
  const updated=prepared.proposals.filter(r=>!selected || selected.has(r.scene.screenId));
  const proposed=new Map(updated.map(r=>[r.scene.screenId,r.scene]));
  const report=auditStation(records,base.directory,stationId,{points,candidate,proposed});
  const blockers=[...prepared.blockers];
  if (required && !proposed.has(required)) blockers.push(prepared.standard?'请选中标准方案对应的画面。':'当前编辑区有未保存内容，请一并选中当前画面。');
  if (updated.length>16) blockers.push('所选超过 16 张画面，不能拆分同一次联合保存。');
  const invalid = report.issues.filter(i=>i.severity==='error');
  if (joint && invalid.length) blockers.push('联合保存后仍有 '+invalid.length+' 项图模错误，请核对所有受影响画面。');
  if (!joint && invalid.some(i=>proposed.has(i.screenId))) blockers.push('所选画面仍有图模错误，请先处理。');
  if (joint) {
    if (base.rowVersion==='0') blockers.push('请先保存设备目录。');
    if (!updated.length) blockers.push('联合保存须至少包含一张已有画面。');
    if (updated.reduce((sum,r)=>sum+size(r.before),0)>8*1024*1024)
      blockers.push('保存前画面超过 8 MiB，无法为本批次保留回滚内容。');
    for (const {scene} of records) {
      if (primaryIssues(proposed.get(scene.screenId)||scene,candidate).some(i=>i.severity==='error')) {
        blockers.push('“'+scene.name+'”仍有失效的一次接线引用。');break;
      }
    }
  }
  const impacts=new Map(prepared.raw.impacts.map(i=>[i.screenId,i]));
  for (const item of report.impacts) if (!impacts.has(item.screenId) || item.kind==='direct' && impacts.get(item.screenId).kind!=='direct')
    impacts.set(item.screenId,item);
  return {updated,proposed,candidate,joint,report,blockers,pointReview:prepared.pointReview,impacts:[...impacts.values()],
    ready:updated.length>0 && blockers.length===0};
}
