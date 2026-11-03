import {validateScene} from './model.mjs';
const version=v=>typeof v==='string'&&/^[1-9][0-9]{0,19}$/.test(v)&&BigInt(v)<=18446744073709551615n;
export const batchStorageKey=context=>`powercomm.screenBatch.v1:${context.actorUserId||'session'}:${context.projectId}:${context.revisionId}`;
export function readScreenBatch(context,storage=globalThis.localStorage){
  if(!storage)return null;
  try{const raw=storage.getItem(batchStorageKey(context));if(!raw)return null;const value=JSON.parse(raw);
    if(value.projectId!==context.projectId||value.revisionId!==context.revisionId||typeof value.operationId!=='string'||!Array.isArray(value.screens))throw new Error();return value;
  }catch{return {invalid:true};}
}
export function checkBatchResult(body,context,intent){
  if(!body||body.schemaVersion!==1||body.projectId!==context.projectId||body.revisionId!==context.revisionId||body.operationId!==intent.operationId||!version(body.revisionRowVersion)
    ||!Array.isArray(body.screens)||body.screens.length!==intent.screens.length||body.screens.some((s,i)=>s.screenId!==intent.screens[i].screenId||!version(s.rowVersion)||BigInt(s.rowVersion)!==BigInt(intent.screens[i].expectedScreenRowVersion)+1n))throw new Error('画面批次返回范围或版本不匹配，需核查原号');
  return body;
}
export async function saveScreenBatch(client,context,scenes,revisionRowVersion,{storage=globalThis.localStorage,onPending=()=>{},signal}={}){
  let screens,intent;
  try {
  if(readScreenBatch(context,storage))throw new Error('已有画面批次待核验');
  if(!Array.isArray(scenes)||!scenes.length||scenes.length>16)throw new Error('每批需要1～16张画面');
  for(const scene of scenes){const errors=validateScene(scene);if(errors.length)throw new Error(errors[0]);}
  screens=scenes.map(scene=>({scene,expectedScreenRowVersion:'0'}));
  const input=JSON.stringify({schemaVersion:1,projectId:context.projectId,revisionId:context.revisionId,expectedRevisionRowVersion:revisionRowVersion,screens});
  const sha256=Array.from(new Uint8Array(await crypto.subtle.digest('SHA-256',new TextEncoder().encode(input))),v=>v.toString(16).padStart(2,'0')).join('');
  intent={schemaVersion:1,projectId:context.projectId,revisionId:context.revisionId,operationId:crypto.randomUUID(),sha256,screens:screens.map(s=>({screenId:s.scene.screenId,expectedScreenRowVersion:s.expectedScreenRowVersion}))};
  if(new TextEncoder().encode(JSON.stringify({...JSON.parse(input),operationId:intent.operationId})).length>8*1024*1024)throw new Error('画面批次超过8MiB');
  storage.setItem(batchStorageKey(context),JSON.stringify(intent));onPending(intent);
  } catch(error) { error.screenBatchNotSubmitted=true; throw error; }

  try{
    const result=checkBatchResult(await client.saveBatch(intent.operationId,screens,revisionRowVersion,signal),context,intent);
    storage.removeItem(batchStorageKey(context));onPending(null);return result;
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
  storage.removeItem(batchStorageKey(context));return result;
}

// Discover pending operations before any engineering editor is opened after login.
export function findScreenBatches(context,storage=globalThis.localStorage){
  if(!storage||!context.actorUserId||!context.projectId)return [];
  const prefix=`powercomm.screenBatch.v1:${context.actorUserId}:${context.projectId}:`,items=[];
  try{for(let i=0;i<storage.length;i++){const key=storage.key(i);if(!key?.startsWith(prefix))continue;const revisionId=key.slice(prefix.length);items.push({revisionId,intent:readScreenBatch({...context,revisionId},storage)});}}
  catch{return [{revisionId:context.revisionId||'',intent:{invalid:true}}];}
  return items;
}
