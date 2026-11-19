import {createConfigurationLifecycle} from './configuration-lifecycle.mjs';
// In-memory adapter for the original engineering and runtime views.  The
// server owns draft persistence, publication and the current configuration.
const base = '/api/forward-local/v1/';
const generation = value => typeof value === 'string' && /^(0|[1-9][0-9]*)$/.test(value) && BigInt(value) <= 9223372036854775807n;
const uncertainRuntime = code => ['RESPONSE_UNKNOWN','SEND_UNKNOWN','SEND_FAILED','RUNTIME_DISCONNECTED','RESPONSE_INVALID','RESPONSE_UNEXPECTED','RUNTIME_INSTANCE_CHANGED'].includes(code);
const configuration = value => value && value.schemaVersion === 1 && ['channels','points','destinations','mappings'].every(key => Array.isArray(value[key]));
const canonical = value => {
  if (Array.isArray(value)) return value.map(canonical).sort((a,b) => String(a?.id || '').localeCompare(String(b?.id || '')));
  if (value && typeof value === 'object') return Object.fromEntries(Object.keys(value).sort().map(key => [key,canonical(value[key])]));
  return value;
};
export class LocalForwardError extends Error {
  constructor(message,{status=0,code='NETWORK',saved=false,unknown=false,runtimeState='',generation='',sha256=''}={}) {
    super(message);this.name='LocalForwardError';this.status=status;this.code=code;this.saved=saved;this.unknown=unknown;this.runtimeState=runtimeState;this.generation=generation;this.sha256=sha256;
  }
}
export function createLocalForwardClient({csrfToken,fetchImpl=globalThis.fetch,isCurrent=()=>true,onRecovery=()=>{},recoveryDelays=[1000,2000,5000,10000,10000,15000,15000,15000,15000,15000]}={}) {
  async function request(endpoint,{method='GET',json,body,contentType,headers={},signal}={}) {
    if (!isCurrent()) throw new LocalForwardError('会话或页面已经切换。',{code:'CONTEXT_CHANGED'});
    const outgoing={Accept:'application/json',...headers};
    if(method!=='GET'){
      if(!csrfToken)throw new LocalForwardError('会话保护信息缺失。',{code:'CSRF_MISSING'});
      outgoing['X-CSRF-Token']=csrfToken;
    }
    if(json!==undefined){outgoing['Content-Type']='application/json';body=JSON.stringify(json);}
    else if(contentType)outgoing['Content-Type']=contentType;
    let response;
    try {response=await fetchImpl(base+endpoint,{method,credentials:'same-origin',cache:'no-store',headers:outgoing,body,signal});}
    catch(error){if(error.name==='AbortError')throw error;throw new LocalForwardError('无法连接服务。');}
    if (!isCurrent()) throw new LocalForwardError('会话或页面已经切换。',{code:'CONTEXT_CHANGED'});
    if(response.ok && response.headers.get('content-type')?.startsWith('application/zip'))return response.blob();
    let result;try {result=await response.json();}catch{throw new LocalForwardError('服务响应无效。',{status:response.status,code:'INVALID_RESPONSE'});}
    if(!response.ok)throw new LocalForwardError(result.detail||result.message||result.code||'请求失败。',{
      status:response.status,code:result.code||'HTTP_ERROR',saved:result.configurationSaved===true,unknown:result.configurationSaved===true&&uncertainRuntime(result.code),runtimeState:result.runtimeState||'',generation:result.generation||'',sha256:result.sha256||''});
    if(result.schemaVersion!==1||result.ok!==true)throw new LocalForwardError('服务响应无法核验。',{status:response.status,code:'INVALID_RESPONSE'});
    return result;
  }
  async function deadlineRequest(run,timeoutMs) {
    const controller=new AbortController();let timer;
    try{return await Promise.race([run(controller.signal),new Promise((_,reject)=>{timer=setTimeout(()=>{reject(new LocalForwardError('请求超时，请核对当前配置和运行状态。',{code:'NETWORK'}));controller.abort();},timeoutMs);})]);}
    finally{clearTimeout(timer);}
  }
  async function read(signal) {
    const result=await request('configuration',{signal});
    if(!generation(result.generation)||!configuration(result.configuration)||!/^[a-f0-9]{64}$/.test(result.sha256))
      throw new LocalForwardError('当前配置响应无法核验。',{code:'INVALID_RESPONSE'});
    return result;
  }
  async function settleRuntime(receipt) {
    if(receipt.runtimeState!=='starting'||!generation(receipt.generation))return receipt;
    const until=Date.now()+15000;
    while(Date.now()<until) {
      try {
        const status=await deadlineRequest(signal=>request('status',{signal}),Math.min(3000,Math.max(1,until-Date.now())));
        if(status.generation!==receipt.generation||(receipt.sha256&&status.sha256!==receipt.sha256))return {...receipt,runtimeState:'unknown'};
        if(status.runtimeState!=='starting')return {...receipt,runtimeState:status.runtimeState||'unknown'};
      } catch(error) {
        if(error.saved&&['error','stopped'].includes(error.runtimeState)&&(!receipt.sha256||(error.generation===receipt.generation&&error.sha256===receipt.sha256)))throw error;
        return {...receipt,runtimeState:'unknown'};
      }
      await new Promise(resolve=>setTimeout(resolve,Math.min(750,Math.max(0,until-Date.now()))));
    }
    return {...receipt,runtimeState:'unknown'};
  }
  async function reconcileSavedActivation(error,expectedGeneration) {
    if(!error.saved || !uncertainRuntime(error.code)
       || !generation(error.generation) || BigInt(error.generation)!==BigInt(expectedGeneration)+1n || !/^[a-f0-9]{64}$/.test(error.sha256))return null;
    const receipt={schemaVersion:1,ok:true,configurationSaved:true,generation:error.generation,sha256:error.sha256,code:'RECOVERED',runtimeState:'unknown'};
    try {
      const status=await deadlineRequest(signal=>request('status',{signal}),15000);
      if(status.generation!==receipt.generation||status.sha256!==receipt.sha256)return receipt;
      if(!['running','degraded','starting','stopped','error'].includes(status.runtimeState))return receipt;
      return settleRuntime({...receipt,runtimeState:status.runtimeState});
    } catch(statusError) {
      if(statusError.saved&&statusError.generation===receipt.generation&&statusError.sha256===receipt.sha256&&['error','stopped'].includes(statusError.runtimeState))throw statusError;
      return receipt;
    }
  }
  async function reconcileUnacknowledged(candidate,expectedGeneration) {
    onRecovery();
    for(let attempt=0;attempt<=recoveryDelays.length;attempt++) {
      if(!isCurrent()) throw new LocalForwardError('会话或页面已经切换。',{code:'CONTEXT_CHANGED'});
      if(attempt) await new Promise(resolve=>setTimeout(resolve,recoveryDelays[attempt-1]));
      try {
        const current=await deadlineRequest(signal=>read(signal),60000);
        const expected=BigInt(expectedGeneration), actual=BigInt(current.generation);
        if ((actual===expected || actual===expected+1n)
            && JSON.stringify(canonical(current.configuration))===JSON.stringify(canonical(candidate)))
          return settleRuntime({...current,code:'RECOVERED',configurationSaved:true,runtimeState:'starting'});
        return null;
      } catch(error) {
        if(!isCurrent() || error.status===401 || error.status===403) throw error;
        // A failed read cannot determine the outcome of the already-dispatched write.
        // Retry reads only; exhausted or invalid evidence remains unknown.
      }
    }
    return null;
  }
  async function apply(candidate,expectedGeneration) {
    if(!configuration(candidate)||!generation(expectedGeneration))throw new LocalForwardError('配置或代次无效。',{code:'INVALID_INPUT'});
    let receipt;
    try{receipt=await deadlineRequest(signal=>request('apply',{method:'POST',json:{schemaVersion:1,expectedGeneration,configuration:candidate},signal}),900000);}
    catch(error){
      if(error.name==='AbortError')throw error;
      const recovered=await reconcileSavedActivation(error,expectedGeneration);
      if(recovered)return recovered;
      const unknown=error.code==='NETWORK'||(error.code==='INVALID_RESPONSE'&&error.status>=200&&error.status<300)
        || ([502,503,504].includes(error.status)&&!error.saved&&['HTTP_ERROR','INVALID_RESPONSE'].includes(error.code));
      if(!unknown)throw error;
      const current=await reconcileUnacknowledged(candidate,expectedGeneration);
      if(current)return current;
      throw new LocalForwardError('保存结果未知，请读取当前配置和运行状态后再操作。',{code:'SAVE_UNKNOWN',unknown:true});
    }
    return settleRuntime(receipt);
  }
  const lifecycle=createConfigurationLifecycle({isCurrent,onRecovery,recoveryDelays,
    saveDraft:(draftId,candidate,expectedGeneration)=>deadlineRequest(signal=>request('draft',{method:'POST',json:{schemaVersion:1,draftId,expectedGeneration,configuration:candidate},signal}),900000),
    readDraft:draftId=>deadlineRequest(signal=>request('draft?'+new URLSearchParams({draftId}),{signal}),60000),
    publishDraft:draftId=>deadlineRequest(signal=>request('publish',{method:'POST',json:{schemaVersion:1,draftId},signal}),900000),
    readRuntime:()=>deadlineRequest(signal=>request('status',{signal}),15000),
  });
  return {
    read,apply,
    async saveAndPublish(candidate,expectedGeneration) {
      if(!configuration(candidate)||!generation(expectedGeneration))throw new LocalForwardError('配置或代次无效。',{code:'INVALID_INPUT'});
      return settleRuntime(await lifecycle.saveAndPublish(candidate,expectedGeneration));
    },
    async directory(signal){
      const result=await request('directory',{signal});
      if(!generation(result.generation)||!/^[a-f0-9]{64}$/.test(result.sha256)||result.configuration?.schemaVersion!==1||!Array.isArray(result.configuration.channels)||!Array.isArray(result.configuration.destinations))
        throw new LocalForwardError('通道目录响应无法核验。',{code:'INVALID_RESPONSE'});
      return result;
    },
    async selection(generationValue,sha256,signal){
      if(!generation(generationValue)||!/^[a-f0-9]{64}$/.test(sha256))throw new LocalForwardError('配置代次无效。',{code:'INVALID_INPUT'});
      const result=await request('selection?'+new URLSearchParams({generation:generationValue,sha256}),{signal});
      if(result.generation!==generationValue||result.sha256!==sha256||!configuration(result.configuration))
        throw new LocalForwardError('转发点响应无法核验。',{code:'INVALID_RESPONSE'});
      return result;
    },
    status:()=>request('status'),
    retry:()=>request('retry',{method:'POST',json:{schemaVersion:1}}),
    parsePoints:fields=>request('point-table/parse',{method:'POST',json:{...fields,schemaVersion:1}}),
    backup:()=>request('backup'),
    previewBackup:archive=>request('backup/preview',{method:'POST',body:archive,contentType:'application/zip'}),
    restoreBackup:async(archive,expectedGeneration,expectedConfiguration)=>{
      if(!generation(expectedGeneration))throw new LocalForwardError('配置代次无效。',{code:'INVALID_INPUT'});
      if(!configuration(expectedConfiguration))throw new LocalForwardError('备份预览无效。',{code:'INVALID_INPUT'});
      let receipt;
      try{receipt=await deadlineRequest(signal=>request('backup/restore',{method:'POST',body:archive,contentType:'application/zip',headers:{'X-Expected-Generation':expectedGeneration},signal}),300000);}
      catch(error){
        if(error.name==='AbortError')throw error;
        const recovered=await reconcileSavedActivation(error,expectedGeneration);
        if(recovered)return recovered;
        const unknown=error.code==='NETWORK'||(error.code==='INVALID_RESPONSE'&&error.status>=200&&error.status<300);
        if(!unknown)throw error;
        try{const current=await deadlineRequest(signal=>read(signal),20000);if(JSON.stringify(canonical(current.configuration))===JSON.stringify(canonical(expectedConfiguration)))
          return {...current,code:'RECOVERED',configurationSaved:true};}catch{}
        throw new LocalForwardError('恢复结果未知，请读取当前配置和运行状态后再操作。',{code:'SAVE_UNKNOWN',unknown:true});
      }
      return settleRuntime(receipt);
    },
    points:ids=>request('points?'+ids.map(id=>'pointId='+encodeURIComponent(id)).join('&')),
    catalog:(fields,signal)=>request('catalog?'+new URLSearchParams(fields),{signal}),
    channels:ids=>request('channels?'+ids.map(id=>'channelId='+encodeURIComponent(id)).join('&')),
    events:(epoch,after)=>request('events?'+new URLSearchParams({epoch,after})),
    async diagnostics(){
      let response;try{response=await fetchImpl(base+'diagnostics',{credentials:'same-origin',cache:'no-store',headers:{Accept:'application/json'}});}catch{throw new LocalForwardError('无法连接服务。');}
      if(!isCurrent())throw new LocalForwardError('会话或页面已经切换。',{code:'CONTEXT_CHANGED'});
      if(!response.ok)throw new LocalForwardError('读取运行日志失败。',{status:response.status,code:'HTTP_ERROR'});
      let result;try{result=await response.json();}catch{throw new LocalForwardError('日志响应无效。',{code:'INVALID_RESPONSE'});}
      if(!Array.isArray(result.entries)||result.entries.length>1024||typeof result.dropped!=='string'||!/^(0|[1-9][0-9]*)$/.test(result.dropped)||result.entries.some(e=>!e||typeof e.time!=='string'||typeof e.level!=='string'||typeof e.category!=='string'||typeof e.message!=='string'))throw new LocalForwardError('日志响应无法核验。',{code:'INVALID_RESPONSE'});
      return result;
    },
  };
}
