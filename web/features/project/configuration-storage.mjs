import {readPendingWrite} from './pending-write.mjs';
// Compatibility adapter for existing publication journals. Migrate a session
// hint only after its durable copy is verified; conflicting hints stay closed.
export function durableConfigurationStorage(storage=globalThis.localStorage,legacy=globalThis.sessionStorage){
  if(storage===undefined)return undefined;
  return {
    getItem(key){const record=readPendingWrite(key,storage,legacy);if(!record)return null;const encoded=JSON.stringify(record);if(storage.getItem(key)===null){storage.setItem(key,encoded);if(storage.getItem(key)!==encoded)throw Error('原任务记录无法持久保存。');}if(legacy?.getItem(key)){legacy.removeItem(key);if(legacy.getItem(key)!==null)throw Error('原任务记录迁移未完成。');}return storage.getItem(key);},
    setItem:(key,value)=>storage.setItem(key,value),
    removeItem(key){storage.removeItem(key);legacy?.removeItem(key);},
  };
}
