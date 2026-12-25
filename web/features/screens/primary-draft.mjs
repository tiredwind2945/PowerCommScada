import {newStableId,validateDirectory} from '../equipment/model.mjs';
import {clearPendingEquipmentOperation,persistPendingEquipmentOperation,readPendingEquipmentOperation} from '../equipment/pending.mjs';
import {semanticEqual} from './common-selection-value.mjs';

export function assertPrimaryVersion(body,page) {
  if (body.projectId !== page.projectId || body.revisionId !== page.revisionId ||
      body.revisionRowVersion !== page.revisionRowVersion)
    throw new Error('设备目录与画面草稿版本不一致，请重新读取画面。');
  return body;
}

// This write only advances the directory revision. It never writes or
// publishes a drawing. Uncertain outcomes remain in the existing receipt UI.
export async function savePrimaryDraft(client,context,original,wiring,signal,onPending,storage,additions=[]) {
  const directory = {...original.directory,primaryWiring:wiring};
  if (additions.length) directory.equipment = [...directory.equipment,...additions];
  const invalid = validateDirectory(directory)[0];
  if (invalid) throw new Error(invalid);
  signal.throwIfAborted();
  const operationId = newStableId('operation');
  if (!persistPendingEquipmentOperation(context,operationId,storage)) throw new Error('设备保存记录不可用或有未核验操作，请先核查。');
  onPending(readPendingEquipmentOperation(context,storage));
  const clear = () => {
    clearPendingEquipmentOperation(context,operationId,storage);
    if (readPendingEquipmentOperation(context,storage)) throw new Error('请核查原设备保存操作后继续。');
    onPending(null);
  };
  let receipt;
  try {
    receipt = await client.save(directory,original.rowVersion,original.revisionRowVersion,operationId,signal);
  } catch (e) {
    if ([400,401,403,409,413,422].includes(e.status)) clear();
    throw e;
  }
  signal.throwIfAborted();
  const saved = await client.draft(signal);
  const byId = new Map(saved.directory.equipment.map(e => [e.equipmentId,e]));
  if (saved.rowVersion !== receipt.directoryRowVersion || saved.revisionRowVersion !== receipt.revisionRowVersion ||
      !semanticEqual(saved.directory.primaryWiring,wiring) || additions.some(d => !semanticEqual(byId.get(d.equipmentId),d)))
    throw new Error('接线模型保存后又有变化，请核查原操作并重新读取。');
  clear();
  return saved;
}
