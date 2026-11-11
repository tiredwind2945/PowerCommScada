import {validId} from './model.mjs';
const prefix='powercomm.equipment.pending:';
const identity=context=>({projectId:context.projectId,revisionId:context.revisionId,actorUserId:context.actorUserId});
const validScope=scope=>['projectId','revisionId','actorUserId'].every(key=>validId(scope[key]));
const keyFor=scope=>prefix+JSON.stringify([scope.actorUserId,scope.projectId,scope.revisionId]);
const validReference=value=>value && typeof value==='object' && !Array.isArray(value) && Object.keys(value).length===4 && ['projectId','revisionId','operationId','actorUserId'].every(key=>validId(value[key]));
export function readPendingEquipmentOperation(context,storage){
  try{
    const scope=identity(context);if(!validScope(scope))return null;
    const value=JSON.parse((storage ?? globalThis.sessionStorage)?.getItem(keyFor(scope)) || 'null');
    return validReference(value) && ['projectId','revisionId','actorUserId'].every(key=>value[key]===scope[key])?value:null;
  }catch{return null;}
}
export function persistPendingEquipmentOperation(context,operationId,storage){
  try{
    const reference={...identity(context),operationId};if(!validReference(reference))return false;
    const store=storage ?? globalThis.sessionStorage;if(!store)return false;
    const key=keyFor(reference),existing=store.getItem(key);
    // An unconfirmed operation cannot be silently replaced by a new ID.
    if(existing && existing!==JSON.stringify(reference))return false;
    store.setItem(key,JSON.stringify(reference));
    return store.getItem(key)===JSON.stringify(reference);
  }catch{return false;}
}
export function clearPendingEquipmentOperation(context,operationId,storage){
  try{
    const scope=identity(context);if(!validScope(scope))return;
    const store=storage ?? globalThis.sessionStorage,reference=readPendingEquipmentOperation(context,store);
    if(reference?.operationId===operationId)store.removeItem(keyFor(scope));
  }catch{/* The verified UI can proceed; a remaining reference will recheck the same receipt. */}
}

// Discover unfinished writes before a particular engineering workspace mounts.
export function findPendingEquipmentOperations(context,storage=globalThis.sessionStorage){
  if(!storage||!validId(context.actorUserId)||!validId(context.projectId))return [];
  const items=[];
  try{
    for(let i=0;i<storage.length;i++){
      const key=storage.key(i);if(!key?.startsWith(prefix))continue;
      let scope;try{scope=JSON.parse(key.slice(prefix.length));}catch{continue;}
      if(!Array.isArray(scope)||scope.length!==3||scope[0]!==context.actorUserId||scope[1]!==context.projectId||!validId(scope[2]))continue;
      const revisionId=scope[2];items.push({revisionId,intent:readPendingEquipmentOperation({...context,revisionId},storage)||{invalid:true}});
    }
  }catch{return [{revisionId:context.revisionId||'',intent:{invalid:true}}];}
  return items;
}
