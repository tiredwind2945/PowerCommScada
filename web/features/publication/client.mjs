import {recoverPublicationRead} from '../project/publication-read.mjs';
import {createScadaRequester,ScadaApiError} from '../../shared/http/scada-http.mjs';
import {validPublicationBatchIntent} from './pending.mjs';
const identifier=/^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$(?![\s\S])/;
const positive=/^[1-9][0-9]*$(?![\s\S])/;
const sha=/^[a-f0-9]{64}$(?![\s\S])/;
export const validBatchId=value=>typeof value==='string'&&identifier.test(value);
const version=value=>typeof value==='string'&&positive.test(value)&&BigInt(value)<18446744073709551615n;
const validArtifactInputs=node=>[undefined,"legacy","bundle_v1"].includes(node.artifactFormat)&&typeof node.inputCount==='string'&&/^(0|[1-9][0-9]*)$(?![\s\S])/.test(node.inputCount)&&BigInt(node.inputCount)<=100000n&&typeof node.derived==='boolean'&&(node.artifactFormat==='bundle_v1'?node.inputCount!=='0'&&!node.derived:node.inputCount!=='0'||node.derived);
export function validateBatch(value,projectId,batchId){
  if(!value||![1,2].includes(value.schemaVersion)||value.projectId!==projectId||batchId&&value.batchId!==batchId||!validBatchId(value.batchId)||!validBatchId(value.revisionId)||!validBatchId(value.operationId)||!version(value.rowVersion)||!version(value.sourceRowVersion)||!version(value.projectRowVersion)||!sha.test(value.requestSha256)||!['pending_authorization','applying','blocked','committed_waiting_ready','ready'].includes(value.status)||typeof value.runtimeReady!=='boolean'||value.runtimeReady&&value.status!=='ready'||!Array.isArray(value.nodes)||!value.nodes.length||value.nodes.length>16)return false;
  if(value.dataSummary!==undefined){const s=value.dataSummary;const count=v=>typeof v==='string'&&/^(0|[1-9][0-9]*)$(?![\s\S])/.test(v)&&BigInt(v)<=3200000n;
    if(!s||s.schemaVersion!==1||typeof s.configurationApplied!=='boolean'||s.configurationApplied!==(value.status==='ready')||!['pending','partial','complete'].includes(s.state)||!count(s.inputCount)||!count(s.availableCount)||!count(s.unavailableCount)||BigInt(s.availableCount)+BigInt(s.unavailableCount)!==BigInt(s.inputCount)||s.state!==(s.availableCount===s.inputCount?'complete':s.availableCount==='0'?'pending':'partial')||BigInt(s.inputCount)!==value.nodes.reduce((sum,n)=>sum+(/^(0|[1-9][0-9]*)$/.test(n.inputCount)?BigInt(n.inputCount):0n),0n))return false;}
  let previous='';const tasks=new Set();return value.nodes.every(node=>{const good=validBatchId(node.nodeId)&&node.nodeId>previous&&validBatchId(node.publicationId)&&!tasks.has(node.publicationId)&&version(node.artifactRowVersion)&&version(node.taskRowVersion)&&version(node.rowVersion)&&sha.test(node.modelSha256)&&/^(0|[1-9][0-9]*)$/.test(node.inputCount)&&(value.schemaVersion===1?node.artifactFormat===undefined:["legacy","bundle_v1"].includes(node.artifactFormat))&&validArtifactInputs(node)&&['pending_authorization','preparing','prepared','activating','node_applied_pending_commit','completed','rejected','failed','actual_unknown','expired'].includes(node.taskStatus);previous=node.nodeId;tasks.add(node.publicationId);return good;});
}
export function createPublicationBatchClient(context,fetcher=globalThis.fetch){
  const rawRequest=createScadaRequester(fetcher,{publicationRecovery:true,timeoutMs:120000}),base='/api/v1/publication-batches';
  const request=(url,options={})=>options.method==='POST'?rawRequest(url,options):recoverPublicationRead(()=>rawRequest(url,options),{current:()=>!options.signal?.aborted});
  const query=fields=>new URLSearchParams({projectId:context.projectId,...fields});
  const post=(path,body,signal)=>request(base+path,{method:'POST',signal,headers:{'Content-Type':'application/json','X-CSRF-Token':context.csrfToken},body:JSON.stringify({schemaVersion:1,projectId:context.projectId,...body})});
  function receipt(body,id){if(!validateBatch(body,context.projectId,id))throw new ScadaApiError(502,'批次返回身份、版本或逐节点状态不匹配；请查原批次。');return body;}
  return {
    async sources(revisionId,signal){const body=await request(`${base}/sources?${query({revisionId})}`,{signal});if(body.schemaVersion!==1||body.projectId!==context.projectId||body.revisionId!==revisionId||!version(body.projectRowVersion)||!version(body.revisionRowVersion)||!Array.isArray(body.nodes)||!body.nodes.length||body.nodes.length>16)throw new ScadaApiError(502,'批次来源范围或版本不匹配。');let previous='';for(const n of body.nodes){if(!validBatchId(n.nodeId)||n.nodeId<=previous||!version(n.artifactRowVersion)||!sha.test(n.modelSha256)||!validArtifactInputs(n))throw new ScadaApiError(502,'批次节点来源不完整。');previous=n.nodeId;}return body;},
    async create(source,batchId,operationId,signal){return receipt(await post('',{batchId,operationId,revisionId:source.revisionId,expectedProjectRowVersion:source.projectRowVersion,expectedRevisionRowVersion:source.revisionRowVersion,nodes:source.nodes.map(({nodeId,artifactRowVersion})=>({nodeId,artifactRowVersion}))},signal),batchId);},
    async find(batchId,signal){return receipt(await request(`${base}?${query({batchId})}`,{signal}),batchId);},
    async operation(operationId,signal){const body=receipt(await request(`${base}/operations?${query({operationId})}`,{signal}));if(body.operationReceipt!==true||body.queriedOperationId!==operationId)throw new ScadaApiError(502,'原操作回执无效。');return body;},
    async submitIntent(intent,signal){if(!validPublicationBatchIntent(intent,context))throw new ScadaApiError(400,'原批次请求与当前操作者或工程不匹配。');return receipt(await post(intent.action==='create'?'':'/'+intent.action,intent.request,signal),intent.request.batchId);},
    async retryKnownOld(batch,nodeId,operationId,signal){return receipt(await post('/retry-known-old',{batchId:batch.batchId,nodeId,operationId,expectedBatchRowVersion:batch.rowVersion},signal),batch.batchId);},
    async command(batch,operationId,dispatch,signal){return receipt(await post(dispatch?'/dispatch':'/reconcile',{batchId:batch.batchId,operationId,expectedBatchRowVersion:batch.rowVersion},signal),batch.batchId);},
  };
}
