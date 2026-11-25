import {readPendingWrite,rememberPendingWrite,clearPendingWrite,withPendingWriteLock} from './pending-write.mjs';
// Only identities and receipts belong here. Uploaded files and credentials stay
// in the server draft. The lock spans the request and receipt verification.
export function createConfigurationJournal({key,scope,storage=globalThis.localStorage,legacy=globalThis.sessionStorage,locks=globalThis.navigator?.locks}={}) {
  const enabled=storage!==undefined;
  function read(){
    if(!enabled)return null;
    const value=readPendingWrite(key,storage,legacy);
    if(value&& (value.schemaVersion!==1||value.scope!==scope||typeof value.action!=='string'||!value.ref||typeof value.ref!=='object'||Array.isArray(value.ref)))throw Error('原配置操作记录无法核验，请核查原任务。');
    return value;
  }
  return {
    read,
    lock:callback=>enabled?withPendingWriteLock(key,callback,locks):callback(),
    begin(action,ref){if(!enabled)return null;const record={schemaVersion:1,scope,action,ref};rememberPendingWrite(key,record,storage);return record;},
    replace(expected,action,ref){
      if(!enabled)return null;
      const record={schemaVersion:1,scope,action,ref};
      if(JSON.stringify(read())!==JSON.stringify(expected))throw Error('原配置操作已变化，请重新核查。');
      // Replace directly: never expose an empty journal between saved/publish.
      const encoded=JSON.stringify(record);storage.setItem(key,encoded);
      if(storage.getItem(key)!==encoded)throw Error('配置回执未能持久保存，请核查原任务。');
      return record;
    },
    clear(expected){if(enabled)clearPendingWrite(key,expected,storage,legacy);},
  };
}
