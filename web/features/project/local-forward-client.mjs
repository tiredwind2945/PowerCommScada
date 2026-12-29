import {createConfigurationJournal} from './configuration-journal.mjs';
import {createConfigurationLifecycle} from './configuration-lifecycle.mjs';
// In-memory adapter for the original engineering and runtime views.  The
// server owns draft persistence, publication and the current configuration.
const base = '/api/forward-local/v1/';
export const MAXIMUM_LOCAL_BACKUP_BYTES=192*1024*1024+4096;
const backupKeys=['channels','points','destinations','mappings'];
function backupPreview(reply) {
  if(!/^[a-f0-9]{64}$/.test(reply?.sha256||''))throw Error('备份摘要无法核验。');
  const counts=reply.counts??(configuration(reply.configuration)?Object.fromEntries(backupKeys.map(key=>[key,reply.configuration[key].length])):null);
  const directory=key=>reply.counts?reply[key]:reply.configuration?.[key]?.slice(0,100);
  if(!counts||!backupKeys.every(key=>Number.isSafeInteger(counts[key])&&counts[key]>=0)||
      !['channels','destinations'].every(key=>{
        const rows=directory(key);
        return Array.isArray(rows)&&rows.length===Math.min(100,counts[key])&&rows.every(row=>typeof row?.name==='string'&&typeof row?.address==='string'&&Number.isInteger(row?.port));
      }))throw Error('备份预览无法核验。');
  return {sha256:reply.sha256,counts,channels:directory('channels'),destinations:directory('destinations')};
}

const generation = value => typeof value === 'string' && /^(0|[1-9][0-9]*)$/.test(value) && BigInt(value) <= 9223372036854775807n;
const uncertainRuntime = code => ['RESPONSE_UNKNOWN','SEND_UNKNOWN','SEND_FAILED','RUNTIME_DISCONNECTED','RESPONSE_INVALID','RESPONSE_UNEXPECTED','RUNTIME_INSTANCE_CHANGED'].includes(code);
const configuration = value => value && value.schemaVersion === 1 && ['channels','points','destinations','mappings'].every(key => Array.isArray(value[key]));
const validDraft = draft => draft&&typeof draft.draftId==='string'&&/^[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}$/.test(draft.draftId)
  &&generation(draft.baseGeneration)&&/^[a-f0-9]{64}$/.test(draft.sha256)&&['draft','publishing','published','failed'].includes(draft.state)
  &&(draft.state==='published'?generation(draft.publishedGeneration)&&[BigInt(draft.baseGeneration),BigInt(draft.baseGeneration)+1n].includes(BigInt(draft.publishedGeneration)):draft.publishedGeneration===null);
const canonical = value => {
  if (Array.isArray(value)) return value.map(canonical).sort((a,b) => String(a?.id || '').localeCompare(String(b?.id || '')));
  if (value && typeof value === 'object') return Object.fromEntries(Object.keys(value).sort().map(key => [key,canonical(value[key])]));
  return value;
};
export class LocalForwardError extends Error {
  constructor(message,{status=0,code='NETWORK',saved=false,unknown=false,runtimeState='',generation='',sha256='',check,reimportReport}={}) {
    super(message);this.name='LocalForwardError';this.status=status;this.code=code;this.saved=saved;this.unknown=unknown;this.runtimeState=runtimeState;this.generation=generation;this.sha256=sha256;this.check=check;this.reimportReport=reimportReport;
  }
}
export function createLocalForwardClient({csrfToken,fetchImpl=globalThis.fetch,isCurrent=()=>true,onRecovery=()=>{},recoveryDelays=[1000,2000,5000,10000,10000,15000,15000,15000,15000,15000],journalOptions}={}) {
  let instanceId='';
  async function request(endpoint,{method='GET',json,body,contentType,headers={},signal,retryIndex=0}={}) {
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
    const busyRetryDelays=[100,250,500,1000];
    if(method==='GET'&&response.status===503&&result.code==='WORKER_BUSY'&&retryIndex<busyRetryDelays.length){
      await new Promise(resolve=>setTimeout(resolve,busyRetryDelays[retryIndex]));
      if(signal?.aborted)throw signal.reason;
      return request(endpoint,{headers,signal,retryIndex:retryIndex+1});
    }
    if(!response.ok)throw new LocalForwardError(result.detail||result.message||result.code||'请求失败。',{
      status:response.status,code:result.code||'HTTP_ERROR',saved:result.configurationSaved===true,unknown:result.configurationSaved===true&&uncertainRuntime(result.code),runtimeState:result.runtimeState||'',generation:result.generation||'',sha256:result.sha256||'',check:result.check,reimportReport:result.reimportReport});
    if(result.schemaVersion!==1||result.ok!==true)throw new LocalForwardError('服务响应无法核验。',{status:response.status,code:'INVALID_RESPONSE'});
    if(result.instanceId){
      if(typeof result.instanceId!=='string'||!/^[A-Za-z0-9][A-Za-z0-9:-]{0,127}$/.test(result.instanceId))throw new LocalForwardError('实例身份无法核验。',{code:'INVALID_RESPONSE'});
      if(instanceId&&instanceId!==result.instanceId)throw new LocalForwardError('实例身份已变化，请重新登录。',{code:'INSTANCE_CHANGED',unknown:true});
      instanceId=result.instanceId;
    }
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
  async function localDirectory(signal,{includeSourceFiles=false}={}){
      const result=await request('directory'+(includeSourceFiles?'?includeSourceFiles=true':''),{signal});
      if(!generation(result.generation)||!/^[a-f0-9]{64}$/.test(result.sha256)||result.configuration?.schemaVersion!==1||!Array.isArray(result.configuration.channels)||!Array.isArray(result.configuration.destinations))
        throw new LocalForwardError('通道目录响应无法核验。',{code:'INVALID_RESPONSE'});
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
  let journal;
  async function pendingJournal(){
    if(!instanceId&&(journalOptions?.storage!==undefined||globalThis.localStorage!==undefined))await read();
    if(!instanceId&&(journalOptions?.storage||globalThis.localStorage))throw new LocalForwardError('实例身份无法核验，未发送请求。',{code:'INSTANCE_UNKNOWN'});
    return journal ||= createConfigurationJournal({key:`powercomm.configuration:local:${instanceId}`,scope:`local:${instanceId}:admin`,...journalOptions});
  }
  async function discardChecked(draft){
    try{return await request('draft/discard',{method:'POST',json:{schemaVersion:1,draftId:draft.draftId,expectedGeneration:draft.baseGeneration,sha256:draft.sha256}});}
    catch(error){
      if(!error.status||error.status===408||error.status>=500){
        try{await request('draft?'+new URLSearchParams({draftId:draft.draftId}));}
        catch(readError){if(readError.code==='DRAFT_NOT_FOUND')return {ok:true};}
        error.unknown=true;
      }
      throw error;
    }
  }
  async function saveDraft(candidate,expectedGeneration,{replacesDraft}={}) {
    if(!configuration(candidate)||!generation(expectedGeneration))throw new LocalForwardError('配置或代次无效。',{code:'INVALID_INPUT'});
    const log=await pendingJournal();
    return log.lock(async()=>{
      if(!isCurrent())throw new LocalForwardError('会话或页面已经切换。',{code:'CONTEXT_CHANGED'});
      const previous=log.read();
      if(replacesDraft){
        if(!validDraft(replacesDraft)||replacesDraft.baseGeneration!==expectedGeneration||previous&&(previous.ref.draftId!==replacesDraft.draftId||previous.action==='publish'))throw Error('原草稿身份或状态已变化，请重新核查。');
        const fresh=(await request('draft?'+new URLSearchParams({draftId:replacesDraft.draftId}))).draft;
        if(!validDraft(fresh)||!['draft','failed'].includes(fresh.state)||fresh.draftId!==replacesDraft.draftId||fresh.sha256!==replacesDraft.sha256||fresh.baseGeneration!==expectedGeneration)throw Error('原草稿已变化，请重新核查。');
      }
      const draftId=crypto.randomUUID(),ref={draftId,baseGeneration:expectedGeneration,...(replacesDraft?{parentDraft:replacesDraft}:{})};
      let record=replacesDraft&&previous?log.replace(previous,'save',ref):log.begin('save',ref),saved;
      try{
        saved=await lifecycle.saveDraft(candidate,expectedGeneration,{draftId});
        record=log.replace(record,'saved',{...saved,...(replacesDraft?{parentDraft:replacesDraft}:{})});
        if(replacesDraft){await discardChecked(replacesDraft);record=log.replace(record,'saved',saved);}
        return saved;
      }catch(error){
        if(!saved&&Number.isInteger(error.status)&&error.status>=400&&error.status<500&&error.status!==408&&!error.unknown){if(previous)log.replace(record,previous.action,previous.ref);else log.clear(record);}
        if(saved)error.unknown=true;
        throw error;
      }
    });
  }
  async function publishDraft(draft){
    if(!validDraft(draft))throw new LocalForwardError('草稿回执无法核验。',{code:'INVALID_DRAFT_RECEIPT'});
    const log=await pendingJournal();return log.lock(async()=>{
      let record=log.read();const alreadyDispatched=record?.action==='publish';
      if(record&&record.ref.draftId!==draft.draftId)throw Error('另有原配置操作待核查。');
      if(record?.ref.parentDraft)throw Error('新草稿已保存，请先核查并清理被替换的原草稿。');
      // Fresh receipt before explicit continuation; never replay a dispatch
      // whose journal already says publish after a reload.
      const receipt=await request('draft?'+new URLSearchParams({draftId:draft.draftId}));
      if(receipt.draft?.sha256!==draft.sha256||receipt.draft?.baseGeneration!==draft.baseGeneration)throw Error('原草稿已变化，请重新核查。');
      if(alreadyDispatched&&receipt.draft?.state==='draft')throw new LocalForwardError('原发布请求结果尚未确定，请继续核查原任务。',{unknown:true,code:'PUBLICATION_UNKNOWN'});
      if(receipt.draft?.state==='draft')record=record?log.replace(record,'publish',draft):log.begin('publish',draft);
      else if(!record)record=log.begin('observe',receipt.draft);
      try{const result=await settleRuntime(await lifecycle.publishDraft(receipt.draft));log.clear(record);return result;}
      catch(error){if(Number.isInteger(error.status)&&error.status>=400&&error.status<500&&error.status!==408)log.replace(record,'rejected',draft);throw error;}
    });
  }
  return {
    read,apply,saveDraft,publishDraft,
    async readMcpGrant(signal) {
      return (await request('mcp/grant',{signal})).grant;
    },
    async setMcpGrant(enabled) {
      return (await request('mcp/grant',{method:'POST',json:{schemaVersion:1,enabled}})).grant;
    },
    async saveAndPublish(candidate,expectedGeneration){return publishDraft(await saveDraft(candidate,expectedGeneration));},
    async rebuild({operationId, expectedGeneration}) {
      await deadlineRequest(signal=>request('rebuild',{method:'POST',signal,json:{
        schemaVersion:1, operationId, expectedGeneration, confirmation:'重建工程',
      }}), 120000);
    },
    async readRebuild({operationId, expectedGeneration, instanceId: expectedInstance}) {
      const receipt = (await request('draft?'+new URLSearchParams({draftId:operationId}))).draft;
      const current = await read();
      if (!validDraft(receipt) || receipt.draftId!==operationId || receipt.state!=='published'
          || receipt.baseGeneration!==expectedGeneration || BigInt(receipt.publishedGeneration)!==BigInt(expectedGeneration)+1n
          || current.instanceId!==expectedInstance || current.generation!==receipt.publishedGeneration
          || current.sha256!==receipt.sha256 || ['channels','points','destinations','mappings'].some(key=>current.configuration[key].length)) {
        throw new LocalForwardError('原重建回执与当前配置无法匹配。',{code:'REBUILD_RECEIPT_MISMATCH'});
      }
      const status = await settleRuntime(await request('status'));
      if (status.generation!==current.generation || status.sha256!==current.sha256
          || !['stopped','running','degraded'].includes(status.runtimeState)) {
        throw new LocalForwardError('空配置已保存，采集转发停运状态待核验。',{code:'REBUILD_RUNTIME_UNKNOWN',saved:true,unknown:true});
      }
      return status;
    },
    async recoverPending(){
      const log=await pendingJournal();return log.lock(async()=>{
        let record=log.read();const list=await request('drafts');
        if(!Array.isArray(list.drafts)||list.drafts.length>16||!list.drafts.every(validDraft)||new Set(list.drafts.map(d=>d.draftId)).size!==list.drafts.length)throw Error('草稿目录无法核验。');
        if(record){
          let response;
          try{response=await request('draft?'+new URLSearchParams({draftId:record.ref.draftId}));}
          catch(error){
            if(error.code==='DRAFT_NOT_FOUND'&&(record.action==='discard'||(generation(record.ref.baseGeneration)
                && BigInt((await read()).generation)>BigInt(record.ref.baseGeneration)))){
              log.clear(record);return list.drafts.filter(d=>d.draftId!==record.ref.draftId&&d.state!=='published');
            }
            throw error;
          }
          if(record.ref.parentDraft&&!list.drafts.some(d=>d.draftId===record.ref.parentDraft.draftId)){
            try{await request('draft?'+new URLSearchParams({draftId:record.ref.parentDraft.draftId}));}
            catch(error){if(error.code==='DRAFT_NOT_FOUND'){const {parentDraft,...ref}=record.ref;record=log.replace(record,record.action,ref);}else throw error;}
          }
          const draft=response.draft;
          if(!validDraft(draft)||draft.draftId!==record.ref.draftId||draft.baseGeneration!==record.ref.baseGeneration||record.ref.sha256&&draft.sha256!==record.ref.sha256)throw Error('原草稿身份或摘要无法核验。');
          if(draft.state==='published'){const active=await read();if(BigInt(active.generation)<=BigInt(draft.publishedGeneration))await lifecycle.publishDraft(draft);log.clear(record);return list.drafts.filter(d=>d.draftId!==draft.draftId&&d.state!=='published');}
          return [Object.assign({},draft,{replacementPending:!!record.ref.parentDraft,dispatchUncertain:record.action==='publish'&&!['failed','published'].includes(draft.state)}),...list.drafts.filter(d=>d.draftId!==draft.draftId&&d.state!=='published')];
        }
        return list.drafts.filter(d=>d.state!=='published');
      });
    },
    readDraft:async (draftId,signal)=>{const result=await request('draft?'+new URLSearchParams({draftId,includeConfiguration:'true'}),{signal});if(!validDraft(result.draft)||result.draft.draftId!==draftId||!configuration(result.configuration))throw Error('原草稿内容无法核验。');return result;},
    async discardDraft(draft){
      if(!validDraft(draft)||!['draft','failed'].includes(draft.state))throw Error('草稿状态不允许丢弃。');
      const log=await pendingJournal();return log.lock(async()=>{
        let record=log.read();const parent=record?.ref.parentDraft?.draftId===draft.draftId;
        if(record&&record.ref.draftId!==draft.draftId&&!parent)throw Error('请先核查原配置操作。');
        if(!parent)record=record?log.replace(record,'discard',draft):log.begin('discard',draft);
        const result=await discardChecked(draft);
        if(parent){const {parentDraft,...ref}=record.ref;log.replace(record,record.action,ref);}else log.clear(record);
        return result;
      });
    },
    directory:localDirectory,
    async selection(generationValue,sha256,signal){
      if(!generation(generationValue)||!/^[a-f0-9]{64}$/.test(sha256))throw new LocalForwardError('配置代次无效。',{code:'INVALID_INPUT'});
      const result=await request('selection?'+new URLSearchParams({generation:generationValue,sha256}),{signal});
      if(result.generation!==generationValue||result.sha256!==sha256||!configuration(result.configuration))
        throw new LocalForwardError('转发点响应无法核验。',{code:'INVALID_RESPONSE'});
      return result;
    },
    status:()=>request('status'),
    retry:()=>request('retry',{method:'POST',json:{schemaVersion:1}}),
    mmsModel:fields=>deadlineRequest(signal=>request('iec61850/model',{method:'POST',json:{...fields,schemaVersion:1},signal}),60000),
    parsePoints:(fields,signal)=>request('point-table/parse',{method:'POST',signal,json:{...fields,schemaVersion:1}}),
    backup:()=>request('backup'),
    previewBackup:async archive=>backupPreview(await deadlineRequest(signal=>request('backup/preview',{method:'POST',body:archive,
      contentType:'application/zip',headers:{'X-Forward-Backup-Preview':'summary'},signal}),120000)),
    restoreBackup:async(archive,expectedGeneration,expectedConfiguration)=>{
      if(!generation(expectedGeneration))throw new LocalForwardError('配置代次无效。',{code:'INVALID_INPUT'});
      const expectedHash=/^[a-f0-9]{64}$/.test(expectedConfiguration?.sha256||'')?expectedConfiguration.sha256:null;
      if(!expectedHash&&!configuration(expectedConfiguration))throw new LocalForwardError('备份预览无效。',{code:'INVALID_INPUT'});
      let receipt;
      try{receipt=await deadlineRequest(signal=>request('backup/restore',{method:'POST',body:archive,contentType:'application/zip',headers:{'X-Expected-Generation':expectedGeneration},signal}),300000);}
      catch(error){
        if(error.name==='AbortError')throw error;
        const recovered=await reconcileSavedActivation(error,expectedGeneration);
        if(recovered&&(!expectedHash||recovered.sha256===expectedHash))return recovered;
        const unknown=error.code==='NETWORK'||(error.code==='INVALID_RESPONSE'&&error.status>=200&&error.status<300);
        if(!unknown)throw error;
        try{
          const current=expectedHash?await deadlineRequest(signal=>localDirectory(signal),20000):await deadlineRequest(signal=>read(signal),20000);
          if(expectedHash?(current.sha256===expectedHash&&[BigInt(expectedGeneration),BigInt(expectedGeneration)+1n].includes(BigInt(current.generation))):
            JSON.stringify(canonical(current.configuration))===JSON.stringify(canonical(expectedConfiguration)))
            return {...current,code:'RECOVERED',configurationSaved:true};
        }catch{}
        throw new LocalForwardError('恢复结果未知，请读取当前配置和运行状态后再操作。',{code:'SAVE_UNKNOWN',unknown:true});
      }
      if(expectedHash&&receipt.sha256!==expectedHash)throw new LocalForwardError('恢复后摘要与预检不一致，请核对当前配置。',{code:'RESTORE_DIGEST_MISMATCH',unknown:true});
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
