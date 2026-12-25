import {saveScreenBatch} from './batch-save.mjs';
import {validId,validVersion} from '../equipment/model.mjs';
import {refreshPointReview} from './standard-point-review.mjs';
import {loadAuditPoints} from './equipment-audit.mjs';
import {elementReferences} from './collector.mjs';
import {semanticEqual} from './common-selection-value.mjs';
import {portImpact} from './station-audit.mjs';
import {assertPrimaryVersion} from './primary-draft.mjs';

const bytes = value => new TextEncoder().encode(JSON.stringify(value)).length;
const check = (ok,message='工程草稿已变化，请重新进行全站校验。') => {if (!ok) throw new Error(message);};
const positive = value => validVersion(value) && value!=='0';

async function headers(screens,client,signal) {
  const [page,base] = await Promise.all([screens.completeList(signal),client.draft(signal)]);
  signal.throwIfAborted();
  assertPrimaryVersion(base,page);
  requireComplete(page);
  return {page,base};
}

function requireComplete(page) {
  check(page.complete===true && page.screens.length<=100 &&
    new Set(page.screens.map(s => s.screenId)).size===page.screens.length,'未取得完整的授权画面列表，无法校验全站。');
}

async function recordsFor(screens,page,items,signal,progress) {
  let offset=0, count=0, totalBytes=0;
  const records = new Array(items.length);
  async function worker() {
    while (offset<items.length) {
      signal.throwIfAborted();
      const i=offset++, entry=items[i];
      const record = await screens.get(entry.screenId,false,signal);
      signal.throwIfAborted();
      assertPrimaryVersion(record,page);
      check(record.scene.screenId===entry.screenId && entry.rowVersion===record.rowVersion);
      totalBytes+=bytes(record.scene);
      check(totalBytes<=16*1024*1024,'全修订画面超过 16 MiB，已停止校验。');
      records[i]=record;
      progress?.(++count,items.length);
    }
  }
  await Promise.all(Array.from({length:Math.min(items.length,4)},worker));
  return records;
}

// Port editing is also available without a device directory.
export async function loadPortImpact(screens,page,updates,signal) {
  async function readList() {
    const all=await screens.completeList(signal);
    signal.throwIfAborted();
    requireComplete(all);
    assertPrimaryVersion(all,page);
    return all;
  }
  const list=await readList();
  const records=await recordsFor(screens,list,list.screens,signal);
  sameRows(list,await readList());
  return portImpact(records,updates);
}

function sameSource(source,latest) {
  check(source.base.rowVersion===latest.base.rowVersion &&
    source.page.revisionRowVersion===latest.page.revisionRowVersion &&
    source.page.projectId===latest.page.projectId && source.page.revisionId===latest.page.revisionId &&
    semanticEqual(source.base.directory,latest.base.directory));
  sameRows(source.page,latest.page);
}

function sameRows(source,latest) {
  const rows = new Map(latest.screens.map(s => [s.screenId,s.rowVersion]));
  check(rows.size===source.screens.length && source.screens.every(s => rows.get(s.screenId)===s.rowVersion));
}

export async function loadStationSnapshot({screens,client,signal,progress,screenId,rowVersion,base,local}) {
  const source = await headers(screens,client,signal);
  if (base) check(base.revisionRowVersion===source.base.revisionRowVersion &&
    base.rowVersion===source.base.rowVersion && semanticEqual(base.directory,source.base.directory),
    '预览中的设备目录已失效，请返回重新读取或比对。');
  const {page}=source;
  if (screenId) check(page.screens.some(s => s.screenId===screenId && s.rowVersion===rowVersion),
    '请先保存新画面，或重新读取已被他人修改的画面。');
  const records=await recordsFor(screens,page,page.screens,signal,progress);
  // Deduplicate point IDs across sheets and check every page's revision.
  const ids = new Set(source.base.directory.equipment.flatMap(d => d.pointBindings.map(b => b.pointId)));
  for (const {scene} of local ? [...records,{scene:local}] : records)
    for (const r of elementReferences(scene.elements)) ids.add(r.pointId);
  const points=await loadAuditPoints(screens,page,ids,signal,ids.size+256);
  sameSource(source,await headers(screens,client,signal));
  return {...source,records,points};
}

export async function readRollback(screens,source,operationId,signal) {
  check(validId(operationId),'请输入原联合操作号。');
  const receipt=await screens.batchOperation(operationId,signal);
  signal.throwIfAborted();
  const {page,base}=source;
  const rows=new Map(page.screens.map(s => [s.screenId,s.rowVersion]));
  check(receipt.schemaVersion===1 && receipt.projectId===page.projectId && receipt.revisionId===page.revisionId &&
    receipt.operationId===operationId && !receipt.rollbackOf && positive(receipt.directoryRowVersion) &&
    !Object.hasOwn(receipt,'wiringBefore') && Array.isArray(receipt.screens) && receipt.screens.length>=1 &&
    receipt.screens.length<=16 && new Set(receipt.screens.map(s=>s.screenId)).size===receipt.screens.length,
    '该操作不是当前草稿可回滚的联合批次。');
  check(receipt.revisionRowVersion===page.revisionRowVersion && receipt.directoryRowVersion===base.rowVersion &&
    (!Object.hasOwn(receipt,'createdScreens') || receipt.createdScreens===true) &&
    receipt.screens.every(s=>(receipt.createdScreens?s.rowVersion==='1':positive(s.rowVersion) && s.rowVersion!=='1') &&
      rows.get(s.screenId)===s.rowVersion),
    '原批次后工程、目录或画面已有变化，不能覆盖后续修改。');
  return receipt;
}

// No local compensation. The original operation remains the sole authority
// on an unknown outcome. Read back every changed row before replacing history.
export async function commitStation({screens,client,context,source,plan,rollbackId,onPending,storage,signal}) {
  const {base,page}=source;
  sameSource(source,await headers(screens,client,signal));
  const rollback = rollbackId && await readRollback(screens,source,rollbackId,signal);
  if (!rollback) check(plan?.ready,'请先解决阻止保存的图模差异。');
  if (!rollback) await refreshPointReview(plan.pointReview,screens,page,signal);
  const docs = rollback ? [] : plan.updated.map(r=>r.scene);
  const expectedVersions = new Map(rollback ? rollback.screens.map(r=>[r.screenId,r.rowVersion]) :
    plan.updated.map(r=>[r.scene.screenId,r.rowVersion]));
  const wiringUpdate = rollback || plan.joint ? {schemaVersion:1,expectedDirectoryRowVersion:base.rowVersion,
    ...(rollback ? {rollbackOf:rollbackId} : {directory:plan.candidate,...(plan.createScreens && {createScreens:true})})} : undefined;
  const receipt = await saveScreenBatch(screens,context,docs,page.revisionRowVersion,
    {onPending,storage,expectedVersions,signal,wiringUpdate,rollbackCreated:!!rollback?.createdScreens});
  try {
    const latest = await headers(screens,client,signal);
    check(latest.page.revisionRowVersion===receipt.revisionRowVersion &&
      latest.base.rowVersion===(receipt.directoryRowVersion || base.rowVersion));
    if (!rollback) check(semanticEqual(latest.base.directory,plan.candidate));
    const rows = new Map(latest.page.screens.map(s => [s.screenId,s.rowVersion]));
    if (receipt.createdScreens) {
      const original=new Map(page.screens.map(s=>[s.screenId,s.rowVersion]));
      for (const {screenId} of receipt.screens) {
        if (rollback) check(original.delete(screenId) && !rows.has(screenId));
        else check(!original.has(screenId));
      }
      check(rows.size===original.size+(rollback?0:docs.length) &&
        [...original].every(([id,v])=>rows.get(id)===v));
      if (rollback) return {...latest,records:[],receipt};
    }
    check(receipt.screens.every(s => rows.get(s.screenId)===s.rowVersion));
    const records = await recordsFor(screens,latest.page,receipt.screens,signal);
    if (!rollback) check(records.every((r,i)=>semanticEqual(r.scene,docs[i])));
    return {...latest,records,receipt};
  } catch {
    const e = new Error('批次已提交，但读回未完成或版本已变化。请重新读取草稿，勿重复提交。');
    e.committed=receipt;
    throw e;
  }
}
