import {randomUuid, sha256Hex} from '../../shared/crypto/browser-crypto.mjs';
import {validateScene} from './model.mjs';
import {validId,validateDirectory} from '../equipment/model.mjs';
const version=v=>typeof v==='string'&&/^[1-9][0-9]{0,19}$/.test(v)&&BigInt(v)<=18446744073709551615n;
export const batchStorageKey=context=>`powercomm.screenBatch.v1:${context.actorUserId||'session'}:${context.projectId}:${context.revisionId}`;
const lastWiringKey = context => 'powercomm.lastWiringBatch.v1:'+JSON.stringify([context.actorUserId,context.projectId,context.revisionId]);
export function lastWiringBatch(context,storage=globalThis.localStorage) {
  try {
    const id = storage.getItem(lastWiringKey(context));
    return validId(id) ? id : '';
  } catch {return '';}
}
// Only retain a lookup key. The server owns both the before-image and the
// authority to decide whether it is still safe to roll it back.
function completeBatch(storage,context,intent) {
  if (intent.expectedDirectoryRowVersion) {
    if (intent.rollbackOf) storage.removeItem(lastWiringKey(context));
    else storage.setItem(lastWiringKey(context),intent.operationId);
  }
  storage.removeItem(batchStorageKey(context));
}
export function readScreenBatch(context,storage=globalThis.localStorage){
  if(!storage)return null;
  try{const raw=storage.getItem(batchStorageKey(context));if(!raw)return null;const value=JSON.parse(raw);
    if(value.projectId!==context.projectId||value.revisionId!==context.revisionId||typeof value.operationId!=='string'||!Array.isArray(value.screens))throw new Error();return value;
  }catch{return {invalid:true};}
}
export function checkBatchResult(body,context,intent){
  const removing=intent.createdScreens && intent.rollbackOf;
  if(!body||body.createdScreens!==intent.createdScreens||body.schemaVersion!==1||body.projectId!==context.projectId||body.revisionId!==context.revisionId||body.operationId!==intent.operationId||!version(body.revisionRowVersion)
    ||!Array.isArray(body.screens)||body.screens.length!==intent.screens.length||body.screens.some((s,i)=>s.screenId!==intent.screens[i].screenId||(removing?s.rowVersion!=='0' || intent.screens[i].expectedScreenRowVersion!=='1':
        !version(s.rowVersion)||BigInt(s.rowVersion)!==BigInt(intent.screens[i].expectedScreenRowVersion)+1n)))throw new Error('画面批次返回范围或版本不匹配，需核查原号');
  if (intent.expectedDirectoryRowVersion && (!version(body.directoryRowVersion) ||
      BigInt(body.directoryRowVersion)!==BigInt(intent.expectedDirectoryRowVersion)+1n ||
      BigInt(body.revisionRowVersion)!==BigInt(intent.expectedRevisionRowVersion)+1n+BigInt(body.screens.length) ||
      body.rollbackOf!==intent.rollbackOf || Object.hasOwn(body,'wiringBefore')))
    throw new Error('联合批次目录或工程版本不匹配，请核验原操作。');
  return body;
}
export async function saveScreenBatch(client,context,scenes,revisionRowVersion,{storage=globalThis.localStorage,onPending=()=>{},signal,expectedVersions,wiringUpdate,rollbackCreated=false}={}){
  let screens,intent;
  try {
  if(readScreenBatch(context,storage))throw new Error('已有画面批次待核验');
  const rollback = !!wiringUpdate?.rollbackOf;
  const creating=wiringUpdate?.createScreens===true;
  if (wiringUpdate && Object.hasOwn(wiringUpdate,'createScreens') && (!creating || rollback) || rollbackCreated && !rollback)
    throw Error('新建与回滚的画面范围不正确。');
  const validExpected=row=>creating?row==='0':rollbackCreated?row==='1':version(row);
  if(!Array.isArray(scenes)||scenes.length>16||(rollback ? !!scenes.length : !scenes.length))throw new Error('每批需要1～16张画面');
  if (wiringUpdate) {
    if (!version(revisionRowVersion) || wiringUpdate.schemaVersion!==1 || !version(wiringUpdate.expectedDirectoryRowVersion) ||
        !(expectedVersions instanceof Map) || !expectedVersions.size || expectedVersions.size>16 ||
        [...expectedVersions].some(([id,row]) => !validId(id) || !validExpected(row))) throw new Error('图模版本无效，请重新校验。');
    if (rollback ? !validId(wiringUpdate.rollbackOf) || !!wiringUpdate.directory :
        !wiringUpdate.directory?.primaryWiring || wiringUpdate.directory.projectId!==context.projectId ||
        validateDirectory(wiringUpdate.directory).length) throw new Error('联合保存的目录或回滚操作号无效。');
  }
  for(const scene of scenes){const errors=validateScene(scene);if(errors.length)throw new Error(errors[0]);}
  if (!rollback && expectedVersions !== undefined && (!(expectedVersions instanceof Map) || expectedVersions.size !== scenes.length
    || new Set(scenes.map(s => s.screenId)).size !== scenes.length
    || scenes.some(s => s.projectId !== context.projectId || !validExpected(expectedVersions.get(s.screenId)))))
    throw new Error('更新批次缺少有效的画面版本，请重新预览。');
  screens=scenes.map(scene=>({scene,expectedScreenRowVersion:expectedVersions?.get(scene.screenId) ?? '0'}));
  const input=JSON.stringify({schemaVersion:1,projectId:context.projectId,revisionId:context.revisionId,expectedRevisionRowVersion:revisionRowVersion,screens,wiringUpdate});
  const sha256=await sha256Hex(new TextEncoder().encode(input));
  intent={schemaVersion:1,projectId:context.projectId,revisionId:context.revisionId,operationId:randomUuid(),sha256,screens:screens.map(s=>({screenId:s.scene.screenId,expectedScreenRowVersion:s.expectedScreenRowVersion}))};
  if(new TextEncoder().encode(JSON.stringify({...JSON.parse(input),operationId:intent.operationId})).length>8*1024*1024)throw new Error('画面批次超过8MiB');
  if (wiringUpdate) {
    if (creating || rollbackCreated) intent.createdScreens=true;
    intent.expectedRevisionRowVersion=revisionRowVersion;
    intent.expectedDirectoryRowVersion=wiringUpdate.expectedDirectoryRowVersion;
    if (rollback) {
      intent.rollbackOf=wiringUpdate.rollbackOf;
      intent.screens=Array.from(expectedVersions,([screenId,expectedScreenRowVersion]) => ({screenId,expectedScreenRowVersion}));
    }
  }
  signal?.throwIfAborted();
  if(readScreenBatch(context,storage))throw new Error('已有画面批次待核验');
  storage.setItem(batchStorageKey(context),JSON.stringify(intent));onPending(intent);
  } catch(error) { error.screenBatchNotSubmitted=true; throw error; }

  try{
    const result=checkBatchResult(await client.saveBatch(intent.operationId,screens,revisionRowVersion,signal,wiringUpdate),context,intent);
    completeBatch(storage,context,intent);onPending(null);return result;
  }catch(error){
    // Only a definite pre-commit rejection releases this intent. Timeouts,
    // malformed success responses and 5xx retain the original operation ID.
    if([400,401,403,409,413,422].includes(error.status)){storage.removeItem(batchStorageKey(context));onPending(null);}
    throw error;
  }
}
export async function reconcileScreenBatch(client,context,intent,{storage=globalThis.localStorage,signal}={}){
  if(intent.invalid)throw new Error('本地核验记录损坏，保留保护；请由维护人员核查');
  const result=checkBatchResult(await client.batchOperation(intent.operationId,signal),context,intent);
  completeBatch(storage,context,intent);return result;
}

// Discover pending operations before any engineering editor is opened after login.
export function findScreenBatches(context,storage=globalThis.localStorage){
  if(!storage||!context.actorUserId||!context.projectId)return [];
  const prefix=`powercomm.screenBatch.v1:${context.actorUserId}:${context.projectId}:`,items=[];
  try{for(let i=0;i<storage.length;i++){const key=storage.key(i);if(!key?.startsWith(prefix))continue;const revisionId=key.slice(prefix.length);items.push({revisionId,intent:readScreenBatch({...context,revisionId},storage)});}}
  catch{return [{revisionId:context.revisionId||'',intent:{invalid:true}}];}
  return items;
}
