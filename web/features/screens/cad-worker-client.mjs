export function createCadWorkerClient(factory=()=>new Worker(new URL('./cad-layout-worker.mjs',import.meta.url),{type:'module'})) {
  let worker=null,serial=0;const pending=new Map();
  function close(reason='CAD 读取已取消。'){worker?.terminate();worker=null;for(const {reject,timer} of pending.values()){clearTimeout(timer);reject(Error(reason));}pending.clear();}
  function request(command,fields={}){
    if(!worker){worker=factory();const instance=worker;worker.onmessage=({data})=>{if(worker!==instance)return;const p=pending.get(data?.requestId);if(!p)return;pending.delete(data.requestId);clearTimeout(p.timer);data.ok?p.resolve(data.result):p.reject(Error(data.error?.message||'CAD 转换失败。'));};worker.onerror=()=>{if(worker===instance)close('CAD 读取失败，请重新选择原图。');};}
    const requestId=++serial;
    return new Promise((resolve,reject)=>{const timer=setTimeout(()=>{close('CAD 读取超过 20 秒，请裁剪原图后重试。');},20000);pending.set(requestId,{resolve,reject,timer});try{worker.postMessage({command,requestId,...fields});}catch(error){pending.delete(requestId);clearTimeout(timer);reject(error);}});
  }
  return {load:file=>request('load',{file}),parse:options=>request('parse',{options}),close};
}
