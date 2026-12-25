import {semanticEqual} from './common-selection-value.mjs';
import {checkedScene, includeSnapshot, versionsOf} from './master-library.mjs';
import {mergeMasterInstance} from './master-merge.mjs';

export function reviewInstances(source, target, record, options = {}) {
  const {scene} = record;
  const local = versionsOf(source, target.master.id), remote = versionsOf(scene, target.master.id);
  if (!local.length || !semanticEqual(local[0], target)) throw new Error('目标母版已变化，请重新打开预览。');
  if (scene.projectId !== source.projectId) throw new Error('只能更新当前工程的画面。');
  const versions = new Map(remote.map(t => [t.id, t]));
  const conflict = remote.some(t => local.some(v => v.master.version === t.master.version && !semanticEqual(t, v)));
  const rows = [], groups = new Map();
  for (const e of scene.elements) if (e.groupId) {
    if (!groups.has(e.groupId)) groups.set(e.groupId, []);
    groups.get(e.groupId).push(e);
  }
  let prepared, capacityError;
  if (remote.length && !conflict && remote[0].master.version < target.master.version) {
    try { prepared = checkedScene(includeSnapshot(scene, target)); }
    catch (error) { capacityError = error.message; }
  }
  for (const [groupId, members] of groups) {
    const ref = members.find(e => e.componentRef)?.componentRef, base = versions.get(ref?.templateId);
    if (!base) continue;
    const current = base.master.version === target.master.version;
    const name = members.find(e => e.kind === 'text' && !e.binding && !e.bindingSlot && e.text.trim())?.text || '实例 ' + (rows.length + 1);
    const row = {key:scene.screenId + '/' + groupId, groupId, name, base, current, members, changes:[], error:'',
      bindingCount:members.reduce((n, e) => n + Number(!!e.binding) + Object.keys(e.statusBindings ?? {}).length, 0)};
    rows.push(row);
    try {
      if (conflict) throw new Error('同一母版版本存在不同快照，请核对来源。');
      if (remote[0].master.version > target.master.version) throw new Error('目标画面已有更高版本，禁止降级。');
      if (!local.some(t => t.id === base.id && semanticEqual(t, base))) throw new Error('源画面缺少此实例的基准版本，请核对母版来源。');
      if (capacityError) throw new Error(capacityError);
      prepared ??= includeSnapshot(scene, target);
      const result = mergeMasterInstance(prepared, groupId, target, options);
      row.changes = result.changes;
      row.after = result.scene.elements.filter(e => e.groupId === groupId);
      row.resources = result.scene.resources;
    } catch (error) { row.error = error.message; }
  }
  return {record, rows, target, options, prepared};
}

// Recompute against an accumulating immutable scene. Two updates touching the
// same external wire must be reviewed separately, not silently combined.
export function applyUpgradePlan(plans, selected) {
  if (!selected.size) throw new Error('请勾选要更新的实例。');
  const remaining = new Set(selected), updated = [];
  for (const {record, prepared, rows, target, options} of plans) {
    let next = prepared, count = 0;
    const affectedWires = new Set();
    for (const row of rows) if (selected.has(row.key)) {
      if (!remaining.delete(row.key) || row.current || row.error) throw new Error(row.error || '预览已变化，请重新选择实例。');
      const result = mergeMasterInstance(next, row.groupId, target, options);
      for (const change of result.changes) if (change.field === 'externalWire') {
        if (affectedWires.has(change.memberId)) throw new Error('所选实例共用一条受影响的外部连线，请分批更新。');
        affectedWires.add(change.memberId);
      }
      next = result.scene;
      count++;
    }
    if (count) updated.push({scene:checkedScene(next), rowVersion:record.rowVersion, count});
  }
  if (remaining.size) throw new Error('实例已不在当前预览范围内，请重新读取。');
  return updated;
}

export async function readDraftRecords(client, page, ids, signal) {
  if (ids.length < 1 || ids.length > 16 || new Set(ids).size !== ids.length) throw new Error('一次请选择 1～16 张不同的草稿画面。');
  const records = [];
  for (const id of ids) {
    const entry = page.screens.find(s => s.screenId === id);
    if (!entry) throw new Error('画面不在当前目录，请刷新列表。');
    const record = await client.get(id, false, signal);
    if (signal?.aborted) throw new Error('已取消读取。');
    if (record.revisionRowVersion !== page.revisionRowVersion || record.rowVersion !== entry.rowVersion
      || record.scene.screenId !== id || record.scene.projectId !== page.projectId)
      throw new Error('工程或画面版本已变化，请刷新列表后重新预览。');
    records.push(record);
  }
  return records;
}
