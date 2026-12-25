import {validateDirectory} from '../equipment/model.mjs';
import {emptyWiring,pinCount} from '../equipment/primary-wiring.mjs';
import {semanticEqual} from './common-selection-value.mjs';
import {validateScene} from './model.mjs';
import {editorLayers,protectedEditError} from './drawing-layers.mjs';
import {ensureSamePorts} from './electrical-model.mjs';
import {prepareDirect} from './primary-direct.mjs';
import {reversePrimary} from './primary-reverse.mjs';
import {comparePrimary} from './primary-compare.mjs';
import {primaryIssues} from './primary-references.mjs';
import {planPrimaryUpdate} from './primary-update.mjs';
import {assertPrimaryVersion,savePrimaryDraft} from './primary-draft.mjs';

export function planPrimarySync(scene,saved,directory,stationId,options={},layers=editorLayers(scene)) {
  if (saved && (saved.projectId !== scene.projectId || saved.screenId !== scene.screenId))
    throw new Error('比对基准来自其他工程或画面。');
  const additions = [];
  const elements = new Map(scene.elements.map(e => [e.id,e]));
  const equipment = new Map(options.equipment);
  for (const [id,entry] of options.newEquipment || []) {
    const e = elements.get(id);
    if (!e || !pinCount(e.kind) || e.equipmentId || e.primaryRef || entry.stationId!==stationId ||
        entry.category!==e.kind || entry.configurationStatus!=='pending' || entry.slots.length || entry.pointBindings.length)
      throw new Error('只能为未关联的一次设备新建本站待组态设备。');
    additions.push(entry);
    equipment.set(id,entry.equipmentId);
  }
  if (additions.length) directory = {...directory,equipment:[...directory.equipment,...additions]};
  const direct = prepareDirect(scene,directory,stationId,{...options,equipment});
  const reverse = reversePrimary(direct.scene,directory,stationId,{...options,equipment,
    nodes:new Map([...(options.nodes || []),...direct.nodes])});
  const issues = [...direct.issues,...reverse.issues];
  const accepted = new Set(reverse.devices.map(d => d.equipmentId));
  for (const d of additions) if (!accepted.has(d.equipmentId))
    issues.push({elementId:'',message:d.name+' 没有可关联的独立图元，请取消新建设备。',blocking:true});
  const {rows,wiring,subset} = comparePrimary(saved,reverse,directory,stationId,options);
  const unresolved = rows.filter(r => !r.choice).length;
  const modelChanged = !semanticEqual(wiring,directory.primaryWiring || emptyWiring());
  const plan = {direct,reverse,rows,issues,unresolved,modelChanged,wiring,scene,additions,changes:[],
    ready:false,sceneChanged:false};
  if (issues.some(i => i.blocking) || unresolved) return plan;
  try {
    const merged = {...directory,primaryWiring:wiring};
    const error = validateDirectory(merged)[0] || validateScene(reverse.scene)[0];
    if (error) throw new Error(error);
    // Reuse forward reconciliation only for this drawing's chosen members.
    // Do not generate a second set of labels over manually placed artwork.
    const project = rows.some(r => r.choice==='model' || r.choice==='drawing' && r.drawing==='未上图') ||
      reverse.scene.elements.some(e => e.primaryRef?.role.endsWith('Label') &&
        (e.equipmentId ? subset.devices.has(e.equipmentId) : subset.nodes.has(e.primaryRef.nodeId)));
    const update = project ? planPrimaryUpdate(reverse.scene,merged,stationId,layers,false,subset)
      : {scene:reverse.scene,changes:[]};
    const final = update.scene;
    ensureSamePorts(scene,final);
    const blocked = protectedEditError(scene,final,layers);
    if (blocked) throw new Error(blocked);
    const refs = new Map(final.elements.map(e => [e.id,e]));
    let outside;
    for (const issue of primaryIssues(final,merged)) {
      if (issue.severity!=='error') continue;
      const e = refs.get(issue.elementId);
      if (e.equipmentId ? subset.devices.has(e.equipmentId) : subset.nodes.has(e.primaryRef.nodeId))
        throw new Error(issue.message);
      outside = e.id;
    }
    if (outside) issues.push({elementId:outside,message:'本次范围外仍有失效接线，保存画面前请一并处理。',blocking:false});
    if (new TextEncoder().encode(JSON.stringify(final)).length>2*1024*1024)
      throw new Error('同步后画面超过 2 MiB，请拆分画面。');
    plan.changes = update.changes;
    plan.scene = final;
    plan.sceneChanged = !semanticEqual(final,scene);
    plan.ready = plan.sceneChanged || modelChanged;
  } catch (e) {
    issues.push({elementId:'',message:e.message,blocking:true});
  }
  return plan;
}

// A changed directory revision can be reconciled with local edits only while
// the authoritative screen itself has not changed. No speculative CAS advance.
export async function readSyncSources(client,screens,scene,rowVersion,signal) {
  const [base,page] = await Promise.all([client.draft(signal),screens.list(false,signal)]);
  signal.throwIfAborted();
  assertPrimaryVersion(base,page);
  const current = page.screens.find(e => e.screenId === scene.screenId);
  if (scene.projectId !== base.projectId || (current?.rowVersion ?? '0') !== rowVersion)
    throw new Error('服务器上的画面已变更或删除。本地编辑已保留，请先导出画面并重新读取草稿。');
  return {base,page};
}

export async function commitPrimarySync({client,screens,scene,rowVersion,context,source,plan,signal,onPending,storage}) {
  if (!plan.ready || plan.unresolved || plan.issues.some(i => i.blocking))
    throw new Error('接线差异尚未核对完成。');
  const {base,page} = await readSyncSources(client,screens,scene,rowVersion,signal);
  if (base.rowVersion !== source.base.rowVersion || base.revisionRowVersion !== source.base.revisionRowVersion ||
      !semanticEqual(base.directory,source.base.directory))
    throw new Error('比对后工程或接线模型已变化，请重新比对。');
  if (!plan.modelChanged) return page;
  const saved = await savePrimaryDraft(client,context,base,plan.wiring,signal,onPending,storage,plan.additions);
  signal.throwIfAborted();
  return {...page,revisionRowVersion:saved.revisionRowVersion};
}
