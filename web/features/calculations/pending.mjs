import {validId} from './model.mjs';

const prefix = 'powercomm.calculation.pending:';
const scope = context => ({projectId: context.projectId, revisionId: context.revisionId, actorUserId: context.actorUserId});
const validScope = value => ['projectId', 'revisionId', 'actorUserId'].every(key => validId(value[key]));
const keyFor = value => prefix + JSON.stringify([value.actorUserId, value.projectId, value.revisionId]);
const validReference = value => value && typeof value === 'object' && !Array.isArray(value) &&
  Object.keys(value).length === 4 && ['projectId', 'revisionId', 'actorUserId', 'operationId'].every(key => validId(value[key]));

export function readPendingCalculationOperation(context, storage) {
  try {
    const identity = scope(context);
    if (!validScope(identity)) return null;
    const value = JSON.parse((storage ?? globalThis.sessionStorage)?.getItem(keyFor(identity)) || 'null');
    return validReference(value) && ['projectId', 'revisionId', 'actorUserId'].every(key => value[key] === identity[key]) ? value : null;
  } catch { return null; }
}

export function persistPendingCalculationOperation(context, operationId, storage) {
  try {
    const reference = {...scope(context), operationId};
    if (!validReference(reference)) return false;
    const store = storage ?? globalThis.sessionStorage;
    if (!store) return false;
    const key = keyFor(reference), existing = store.getItem(key);
    // A new ID must not replace an unresolved write after a reload or timeout.
    if (existing && existing !== JSON.stringify(reference)) return false;
    store.setItem(key, JSON.stringify(reference));
    return store.getItem(key) === JSON.stringify(reference);
  } catch { return false; }
}

export function clearPendingCalculationOperation(context, operationId, storage) {
  try {
    const identity = scope(context);
    if (!validScope(identity)) return;
    const store = storage ?? globalThis.sessionStorage;
    if (readPendingCalculationOperation(context, store)?.operationId === operationId) store.removeItem(keyFor(identity));
  } catch { /* A retained reference safely queries the same immutable receipt. */ }
}
