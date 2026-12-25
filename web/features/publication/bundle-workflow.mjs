import {durableConfigurationStorage} from '../project/configuration-storage.mjs';
import {withPendingWriteLock} from '../project/pending-write.mjs';
import {recoverPublicationRead} from '../project/publication-read.mjs';
import {createScadaRequester,ScadaApiError} from '../../shared/http/scada-http.mjs';
import {createPublicationBatchClient,validBatchId,validateBatch} from './client.mjs';
import {publicationBatchIntent,validPublicationBatchIntent} from './pending.mjs';
import {createEngineeringWorkflow} from '../project/workflow.mjs';
const key=c=>'powercomm.partition-publication:'+JSON.stringify([c.actorUserId,c.projectId]);
const version=v=>typeof v==='string'&&/^(0|[1-9][0-9]*)$/.test(v)&&BigInt(v)<18446744073709551615n;
export function readBundlePublication(c,storage=durableConfigurationStorage()){
  const raw=storage?.getItem(key(c));if(!raw)return null;
  let v;try{v=JSON.parse(raw);}catch{throw Error('原分区发布记录损坏，请保留记录并核查服务端原批次。');}
  if(raw.length>65536||v.schemaVersion!==1||v.actorUserId!==c.actorUserId||v.projectId!==c.projectId||!validBatchId(v.revisionId)||!validBatchId(v.batchId)||!['preparing','create','dispatch','reconcile','observing'].includes(v.stage)||v.autoRuntime!==undefined&&typeof v.autoRuntime!=='boolean'||v.intent&&!validPublicationBatchIntent(v.intent,c)||v.batch&&!validateBatch(v.batch,c.projectId,v.batchId))throw Error('原分区发布记录无法核验，请查原批次。');
  return v;
}
export function hasBundlePublication(c,storage=durableConfigurationStorage()){try{return !!storage?.getItem(key(c));}catch{return true;}}
export function createBundlePublicationWorkflow(c,{fetcher=globalThis.fetch,storage=durableConfigurationStorage(),onProgress=()=>{},makeId=p=>`${p}-${crypto.randomUUID()}`}={}){
  const rawRequest=createScadaRequester(fetcher,{timeoutMs:120000,publicationRecovery:true});
  const request=(url,options={})=>options.method==='POST'?rawRequest(url,options):recoverPublicationRead(()=>rawRequest(url,options),{current:()=>!options.signal?.aborted});
  const batches=createPublicationBatchClient(c,fetcher);
  const engineering=createEngineeringWorkflow({...c,fetchImpl:fetcher});
  let journal=readBundlePublication(c,storage);
  function retain(value){if(storage?.getItem(key(c))!==(journal?JSON.stringify(journal):null))throw Error('原批次记录已变化，请重新核查。');const encoded=JSON.stringify(value);if(encoded.length>65536||!storage)throw Error('无法保留原发布标识，操作未提交。');storage.setItem(key(c),encoded);if(storage.getItem(key(c))!==encoded)throw Error('原发布标识未保存，操作未提交。');journal=value;onProgress(value);}
  async function metadata(revisionId,nodeId,signal){
    const v=await request('/api/v1/draft-artifacts?'+new URLSearchParams({projectId:c.projectId,revisionId,nodeId}),{signal});
    if(v.schemaVersion!=='1'||v.projectId!==c.projectId||v.revisionId!==revisionId||v.nodeId!==nodeId||!version(v.revisionRowVersion)||v.revisionRowVersion==='0'||!version(v.artifactRowVersion)||typeof v.artifactCurrent!=='boolean')throw new ScadaApiError(502,'工件版本无法核验。');return v;
  }
  // A matching batch ID alone does not prove that the graph revision and
  // every reviewed node artifact are the ones about to be dispatched.
  function verifyReceipt(batch) {
    const creating=journal.intent?.action==='create' ? journal.intent.request : null;
    const prior=journal.batch;
    const nodes=creating?.nodes || prior?.nodes;
    if (batch.revisionId!==journal.revisionId || batch.batchId!==journal.batchId ||
        creating && (batch.sourceRowVersion!==creating.expectedRevisionRowVersion ||
          batch.projectRowVersion!==creating.expectedProjectRowVersion) ||
        prior && (batch.sourceRowVersion!==prior.sourceRowVersion || batch.projectRowVersion!==prior.projectRowVersion) ||
        nodes && (batch.nodes.length!==nodes.length || nodes.some((n,i)=>n.nodeId!==batch.nodes[i].nodeId ||
          n.artifactRowVersion!==batch.nodes[i].artifactRowVersion)))
      throw Error('原批次与已核对的修订或节点工件不一致，请核查原发布。');
    return batch;
  }
  async function command(action,source,batch,signal){
    const intent=publicationBatchIntent(c,action,{source,batch,batchId:journal.batchId,operationId:makeId('op')});
    retain({...journal,stage:action,intent});
    let value;
    try{value=verifyReceipt(await batches.submitIntent(intent,signal));}catch(error){
      if(action!=='dispatch'||error.status&&error.status<500)throw error;
      // Dispatch can close the scope before its HTTP reply is enqueued. Read
      // the original batch only; retain the exact intent and never send again.
      value=verifyReceipt(await batches.find(journal.batchId,signal));retain({...journal,batch:value});return value;
    }
    retain({...journal,stage:'observing',intent:null,batch:value});return value;
  }
  async function publish(revisionId,signal,{autoRuntime=false,runtimeTarget=null,restore,impact}={}){
    if(journal)throw Error('请先核查原批次，不能创建新的发布。');
    if(!validBatchId(revisionId) || impact && (impact.projectId!==c.projectId || impact.revisionId!==revisionId))
      throw Error('工程或修订与发布影响范围不一致。');
    retain({schemaVersion:1,actorUserId:c.actorUserId,projectId:c.projectId,revisionId,batchId:makeId('batch'),stage:'preparing',intent:null,batch:null,autoRuntime:autoRuntime===true,runtimeTarget});
    const target=await engineering.targets(revisionId);
    if(impact&&target.revisionRowVersion!==impact.revisionRowVersion)
      throw Error('草稿已变化，未发布。请重新核对发布影响。');
    if(restore&&(revisionId!==restore.revisionId||target.revisionRowVersion!==restore.rowVersion))throw Error('还原版本已变化，请重新预览并确认。');
    if(!target.nodes.length||target.nodes.length>16)throw Error('发布节点集合无效。');
    for(const nodeId of target.nodes){
      const v=await metadata(revisionId,nodeId,signal);
      if(v.bundlePreparationEnabled!==true)throw Error('当前草稿需要分区发布，但服务尚未启用。草稿已保留，尚未下发；请联系管理员启用分区发布后重新发布。');
      if(v.revisionRowVersion!==target.revisionRowVersion)throw Error('草稿已变化，请重新核验。');
      if(v.artifactCurrent&&v.artifactFormat==='bundle_v1')continue;
      if(v.artifactFormat!=='bundle_v1'&&v.artifactRowVersion!=='0')throw Error('当前修订包含旧格式工件，不能混合发布。');
      // Save the exact expected version before sending. An uncertain reply is
      // resolved only by reading this same revision/node, never by rewriting.
      retain({...journal,artifact:{nodeId,revisionRowVersion:v.revisionRowVersion,artifactRowVersion:v.artifactRowVersion}});
      try{await request('/api/v1/draft-artifacts',{method:'POST',signal,headers:{'Content-Type':'application/json','X-CSRF-Token':c.csrfToken},body:JSON.stringify({schemaVersion:'1',projectId:c.projectId,revisionId,nodeId,artifactFormat:'bundle_v1',expectedRevisionRowVersion:v.revisionRowVersion,expectedArtifactRowVersion:v.artifactRowVersion})});}
      catch(error){if(error.status&&error.status<500)throw error;}
      const saved=await metadata(revisionId,nodeId,signal);
      if(!saved.artifactCurrent||saved.artifactFormat!=='bundle_v1'||saved.revisionRowVersion!==v.revisionRowVersion||BigInt(saved.artifactRowVersion)!==BigInt(v.artifactRowVersion)+1n)throw Error('工件保存结果待核查；未创建或派发任务。');
    }
    const source=await batches.sources(revisionId,signal);
    if(source.revisionRowVersion!==target.revisionRowVersion||source.nodes.some(n=>n.artifactFormat!=='bundle_v1')||source.nodes.map(n=>n.nodeId).join('\n')!==target.nodes.join('\n'))throw Error('完整来源集合已变化，未派发。');
    if(restore||impact){
      const current=await engineering.listDrafts();
      if((current.activeRevisionId||'')!==(restore?.baseRevisionId??impact.activeRevisionId)||
        current.projectRowVersion!==source.projectRowVersion||
        (impact&&impact.projectRowVersion!==source.projectRowVersion))
        throw Error('工程生效版本或发布来源已变化，未发布。请重新核对。');
    }
    const created=await command('create',source,null,signal);
    return command('dispatch',null,created,signal);
  }
  async function check(signal){
    if(!journal)return null;
    if(journal.stage==='preparing'){
      if(journal.artifact)await metadata(journal.revisionId,journal.artifact.nodeId,signal);
      return null;
    }
    const batch=verifyReceipt(await batches.find(journal.batchId,signal));
    retain({...journal,batch});return batch;
  }
  async function dispatchPending(signal){const batch=await check(signal);if(batch?.status!=='pending_authorization')throw Error('原批次已进入执行阶段，请只核查原任务。');return command('dispatch',null,batch,signal);}
  async function reconcile(signal){const batch=await check(signal);if(!batch)throw Error('工件准备阶段没有执行任务。');return command('reconcile',null,batch,signal);}
  async function retryOriginal(signal){
    if(!journal?.intent)throw Error('没有待核查的原请求。');
    try{await batches.operation(journal.intent.request.operationId,signal);return check(signal);}catch(e){if(e.status!==404)throw e;}
    const value=verifyReceipt(await batches.submitIntent(journal.intent,signal));retain({...journal,stage:'observing',intent:null,batch:value});return value;
  }
  function finish(){if(journal?.stage!=='preparing'&&!(journal?.batch?.status==='ready'&&journal.batch.runtimeReady))throw Error('原发布尚未就绪。');storage.removeItem(key(c));journal=null;onProgress(null);}
  const lock=run=>globalThis.window?withPendingWriteLock(key(c),run):run();
  return {publish:(...args)=>lock(()=>publish(...args)),check:(...args)=>lock(()=>check(...args)),dispatchPending:(...args)=>lock(()=>dispatchPending(...args)),reconcile:(...args)=>lock(()=>reconcile(...args)),retryOriginal:(...args)=>lock(()=>retryOriginal(...args)),finish,get journal(){return journal;}};
}
