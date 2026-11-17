let nextId=0;
const operations=new Map(),listeners=new Set();
const notify=()=>{for(const listener of listeners)listener();};

export function beginLocalForwardOperation(label='正在保存并生效') {
  const id=++nextId;operations.set(id,label);notify();let finished=false;
  return ()=>{if(finished)return;finished=true;operations.delete(id);notify();};
}
export function subscribeLocalForwardOperation(listener) {listeners.add(listener);return()=>listeners.delete(listener);}
export function currentLocalForwardOperation() {return [...operations.values()].at(-1)||'';}
