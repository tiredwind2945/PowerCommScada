// A Web Lock serializes check/create/clear across tabs. A durable record keeps
// an interrupted request closed after the lock is released or the tab exits.
export function readPendingWrite(key, storage=globalThis.localStorage, legacy=globalThis.sessionStorage) {
 const current=storage?.getItem(key),previous=legacy?.getItem(key);
 if(current&&previous&&current!==previous)throw Error('发现多条待核查记录，请先核查原操作。');
 const raw=current||previous;if(!raw)return null;
 try{const parsed=JSON.parse(raw);if(!parsed||typeof parsed!=='object'||Array.isArray(parsed))throw Error();return parsed;}catch{throw Error('待核查记录无法读取，请先核查原操作。');}
}
// Call under the same Web Lock used by writers and reconciliation.
export async function migrateLegacyPending(key, transform=async value=>value, storage=globalThis.localStorage, legacy=globalThis.sessionStorage) {
 if(!storage||!legacy)throw Error('浏览器存储不可用，无法迁移待核查记录。');
 const current=storage.getItem(key),raw=legacy.getItem(key);
 if(!raw||current)return readPendingWrite(key,storage,legacy);
 let previous;try{previous=JSON.parse(raw);}catch{throw Error('原待核查记录无法读取。');}
 const migrated=await transform(previous);rememberPendingWrite(key,migrated,storage);
 try{legacy.removeItem(key);if(legacy.getItem(key)!==null)throw Error();}
 catch{try{storage.removeItem(key);}catch{}throw Error('原会话记录迁移未完成，请继续核查。');}
 return migrated;
}
export function rememberPendingWrite(key, record, storage=globalThis.localStorage) {
 if(!storage)throw Error('无法保存待核查记录，未发送请求。');
 const serialized=JSON.stringify(record);
 try {if(storage.getItem(key)!==null)throw Error();storage.setItem(key,serialized);if(storage.getItem(key)!==serialized)throw Error();}
 catch {throw Error('已有待核查记录或存储不可用，未发送请求。');}
}
export function clearPendingWrite(key, expected, storage=globalThis.localStorage, legacy=globalThis.sessionStorage) {
 if(!storage)throw Error('无法清除待核查记录，请核对浏览器存储。');
 const serialized=JSON.stringify(expected);
 try {let found=false;for(const store of [storage,legacy])if(store){const value=store.getItem(key);if(value!==null){found=true;if(value!==serialized)throw Error();}}if(!found)throw Error();for(const store of [storage,legacy])if(store){store.removeItem(key);if(store.getItem(key)!==null)throw Error();}}
 catch {throw Error('待核查记录已变化或无法清除，请重新核查。');}
}
export async function withPendingWriteLock(key, callback, locks=globalThis.navigator?.locks) {
 if(!locks?.request)throw Error('浏览器不支持跨标签写入保护，未发送请求。');
 return locks.request(`powercomm:${key}`,{mode:'exclusive',ifAvailable:true},async lock=>{
  if(!lock)throw Error('另一标签正在处理此工程，请稍后重新读取。');
  return callback();
 });
}
export async function stateMappingDigest(value) {
 if(!globalThis.crypto?.subtle)throw Error('浏览器无法生成核查摘要，未发送请求。');
 const encoded=new TextEncoder().encode(JSON.stringify(['schemaVersion','falseText','trueText','origin','ruleVersion','category'].map(key=>value[key])));
 return Array.from(new Uint8Array(await crypto.subtle.digest('SHA-256',encoded)),b=>b.toString(16).padStart(2,'0')).join('');
}
export const unknownWriteStatus = error => !Number.isInteger(error?.status)||error.status===0||error.status===408||error.status>=500;
