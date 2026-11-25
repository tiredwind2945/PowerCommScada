import {durableConfigurationStorage} from '../project/configuration-storage.mjs';
const id=value=>typeof value==='string'&&/^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$(?![\s\S])/.test(value);
const version=value=>typeof value==='string'&&/^[1-9][0-9]*$(?![\s\S])/.test(value)&&BigInt(value)<18446744073709551615n;
const exact=(value,fields)=>value&&typeof value==='object'&&!Array.isArray(value)&&Object.keys(value).length===fields.length&&fields.every(key=>Object.hasOwn(value,key));
const key=context=>'powercomm.publication-batch.pending:'+JSON.stringify([context.actorUserId,context.projectId]);
export function validPublicationBatchIntent(intent,context){
 if(!exact(intent,['schemaVersion','actorUserId','projectId','action','request'])||intent.schemaVersion!==1||!id(intent.actorUserId)||!id(intent.projectId)||intent.actorUserId!==context.actorUserId||intent.projectId!==context.projectId)return false;
 const r=intent.request,common=['schemaVersion','projectId','batchId','operationId'];
 if(!r||r.schemaVersion!==1||r.projectId!==intent.projectId||!id(r.batchId)||!id(r.operationId))return false;
 if(intent.action==='create'){
  if(!exact(r,[...common,'revisionId','expectedProjectRowVersion','expectedRevisionRowVersion','nodes'])||!id(r.revisionId)||!version(r.expectedProjectRowVersion)||!version(r.expectedRevisionRowVersion)||!Array.isArray(r.nodes)||!r.nodes.length||r.nodes.length>16)return false;
  let previous='';return r.nodes.every(node=>{const good=exact(node,['nodeId','artifactRowVersion'])&&id(node.nodeId)&&node.nodeId>previous&&version(node.artifactRowVersion);previous=node.nodeId;return good;});
 }
 return ['dispatch','reconcile','retry-known-old'].includes(intent.action)&&exact(r,[...common,'expectedBatchRowVersion',...(intent.action==='retry-known-old'?['nodeId']:[])])&&version(r.expectedBatchRowVersion)&&(intent.action!=='retry-known-old'||id(r.nodeId));
}
export function publicationBatchIntent(context,action,{operationId,batchId,source,batch,nodeId}){
 const request={schemaVersion:1,projectId:context.projectId,batchId:batchId||batch?.batchId,operationId,...(action==='create'?{revisionId:source.revisionId,expectedProjectRowVersion:source.projectRowVersion,expectedRevisionRowVersion:source.revisionRowVersion,nodes:source.nodes.map(({nodeId,artifactRowVersion})=>({nodeId,artifactRowVersion}))}:{expectedBatchRowVersion:batch.rowVersion,...(action==='retry-known-old'?{nodeId}:{})})};
 const intent={schemaVersion:1,actorUserId:context.actorUserId,projectId:context.projectId,action,request};
 if(!validPublicationBatchIntent(intent,context))throw Error('批次原请求范围或版本无效。');return intent;
}
export function readPublicationBatchPending(context,storage){
 try{storage??=durableConfigurationStorage();const raw=storage?.getItem(key(context));if(!raw||raw.length>16384)return null;const value=JSON.parse(raw);return validPublicationBatchIntent(value,context)?value:null;}catch{return null;}
}
export function savePublicationBatchPending(context,intent,storage){
 try{storage??=durableConfigurationStorage();if(!validPublicationBatchIntent(intent,context))return false;const encoded=JSON.stringify(intent),old=storage?.getItem(key(context));if(encoded.length>16384||old&&old!==encoded||!storage)return false;storage.setItem(key(context),encoded);return storage.getItem(key(context))===encoded;}catch{return false;}
}
export function clearPublicationBatchPending(context,operationId,storage){
 try{storage??=durableConfigurationStorage();if(readPublicationBatchPending(context,storage)?.request.operationId===operationId)storage.removeItem(key(context));}catch{/* A retained receipt is queried again after refresh. */}
}
