import {readPendingWrite} from './pending-write.mjs';
const validId=value=>typeof value==='string'&&/^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$/.test(value);
export const publicationCacheKey=(actor,project)=>`powercomm-publication:${actor}:${project}`;
export function readPublicationCache(actor,project,storage=globalThis.localStorage,legacy=globalThis.sessionStorage){
  const key=publicationCacheKey(actor,project),record=readPendingWrite(key,storage,legacy);
  if(record&&(!validId(record.publicationId)||!validId(record.revisionId)||!validId(record.nodeId)||typeof record.dispatchAttempted!=='boolean'))throw Error('原发布记录无法核验，请保留记录并查询原任务。');
  return record;
}
export function rememberPublicationCache(actor,project,record,storage=globalThis.localStorage,legacy=globalThis.sessionStorage){
  if(!storage)throw Error('无法保留原发布标识，未下发请求。');
  const key=publicationCacheKey(actor,project),old=readPublicationCache(actor,project,storage,legacy);
  const encoded=JSON.stringify(record);
  storage.setItem(key,encoded);if(storage.getItem(key)!==encoded)throw Error('原发布标识未保存，未下发请求。');
  // Retire the session hint only after its durable replacement is read back.
  if(legacy?.getItem(key)!==null&&legacy?.getItem(key)!==undefined){legacy.removeItem(key);if(legacy.getItem(key)!==null)throw Error('原发布记录迁移未完成，请核查原任务。');}
  return old;
}
export function clearPublicationCache(actor,project,storage=globalThis.localStorage,legacy=globalThis.sessionStorage){
  const key=publicationCacheKey(actor,project);for(const store of [storage,legacy])if(store){store.removeItem(key);if(store.getItem(key)!==null)throw Error('原发布记录无法清除，请重新核查。');}
}
