const prefix = 'powercomm.control.pending:';
const id = value => typeof value === 'string' && /^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$(?![\s\S])/.test(value);
const scope = context => ({projectId: context.projectId, actorUserId: context.actorUserId});
const validScope = value => id(value.projectId) && id(value.actorUserId);
const key = value => prefix + JSON.stringify([value.actorUserId, value.projectId]);
const valid = value => value && typeof value === 'object' && !Array.isArray(value)
  && Object.keys(value).length === 3 && ['projectId', 'actorUserId', 'commandId'].every(field => id(value[field]));

// Only the reference needed for an independently authorized lookup survives a
// page reset. Parameters, target state, CSRF tokens and grants are never stored.
export function readPendingCommand(context, storage) {
  try {
    const current = scope(context); if (!validScope(current)) return null;
    const reference = JSON.parse((storage ?? globalThis.sessionStorage)?.getItem(key(current)) || 'null');
    return valid(reference) && reference.projectId === current.projectId && reference.actorUserId === current.actorUserId ? reference : null;
  } catch { return null; }
}
export function persistPendingCommand(context, commandId, storage) {
  try {
    const reference = {...scope(context), commandId}; if (!valid(reference)) return false;
    const store = storage ?? globalThis.sessionStorage; if (!store) return false;
    const existing = store.getItem(key(reference));
    if (existing && existing !== JSON.stringify(reference)) return false;
    store.setItem(key(reference), JSON.stringify(reference));
    return store.getItem(key(reference)) === JSON.stringify(reference);
  } catch { return false; }
}
export function clearPendingCommand(context, commandId, storage) {
  try {
    const store = storage ?? globalThis.sessionStorage;
    if (readPendingCommand(context, store)?.commandId === commandId) store.removeItem(key(scope(context)));
  } catch { /* Remaining references safely recheck the same command. */ }
}

const targetPrefix='powercomm.control.targets.pending:';
const targetScope=context=>({...scope(context),revisionId:context.revisionId});
const targetKey=value=>targetPrefix+JSON.stringify([value.actorUserId,value.projectId,value.revisionId]);
const validTargetReference=value=>value && typeof value==='object' && !Array.isArray(value) && Object.keys(value).length===4 && ['projectId','actorUserId','revisionId','operationId'].every(field=>id(value[field]));
export function readPendingTargetSave(context,storage){
  try{const current=targetScope(context);if(!validScope(current) || !id(current.revisionId))return null;const value=JSON.parse((storage ?? globalThis.sessionStorage)?.getItem(targetKey(current)) || 'null');return validTargetReference(value) && ['projectId','actorUserId','revisionId'].every(field=>value[field]===current[field])?value:null;}catch{return null;}
}
export function persistPendingTargetSave(context,operationId,storage){
  try{const reference={...targetScope(context),operationId};if(!validTargetReference(reference))return false;const store=storage ?? globalThis.sessionStorage;if(!store)return false;const existing=store.getItem(targetKey(reference));if(existing && existing!==JSON.stringify(reference))return false;store.setItem(targetKey(reference),JSON.stringify(reference));return store.getItem(targetKey(reference))===JSON.stringify(reference);}catch{return false;}
}
export function clearPendingTargetSave(context,operationId,storage){
  try{const store=storage ?? globalThis.sessionStorage;if(readPendingTargetSave(context,store)?.operationId===operationId)store.removeItem(targetKey(targetScope(context)));}catch{/* A remaining reference safely checks the same save. */}
}
