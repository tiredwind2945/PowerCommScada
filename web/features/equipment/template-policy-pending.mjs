import {validId,validVersion} from './model.mjs';
import {canonical} from './template-policy-source.mjs';
const fields=['projectId','revisionId','actorUserId','equipmentId','roleId','mode','targetId','expectedRevision','expectedRowVersion','beforeHash','afterHash'];
const key=c=> 'powercomm.template-policy.pending:'+JSON.stringify([c.actorUserId,c.projectId,c.revisionId]);
const id=value=>validId(value)&&!/[\r\n]/.test(value);
const version=value=>validVersion(value)&&!/[\r\n]/.test(value)&&BigInt(value)<18446744073709551615n;
const valid=value=>value&&Object.keys(value).length===fields.length&&fields.every(k=>Object.hasOwn(value,k))&&
 ['projectId','revisionId','actorUserId','equipmentId','roleId','targetId'].every(k=>id(value[k]))&&['alarm','history'].includes(value.mode)&&
 version(value.expectedRevision)&&value.expectedRevision!=='0'&&version(value.expectedRowVersion)&&['beforeHash','afterHash'].every(k=>/^[0-9a-f]{64}$(?![\s\S])/.test(value[k]));
const inScope=(c,r)=>['projectId','revisionId','actorUserId'].every(k=>id(c[k])&&c[k]===r[k]);
export async function templatePolicyHash(value){
 if(!globalThis.crypto?.subtle)throw new Error('当前浏览器无法计算策略核验摘要，请使用受保护的工程配置入口。');
 const bytes=new TextEncoder().encode(canonical(value));
 return Array.from(new Uint8Array(await crypto.subtle.digest('SHA-256',bytes)),b=>b.toString(16).padStart(2,'0')).join('');
}
export async function templatePolicyReference(context,plan){
 const reference={projectId:context.projectId,revisionId:context.revisionId,actorUserId:context.actorUserId,
  equipmentId:plan.equipmentId,roleId:plan.roleId,mode:plan.mode,targetId:plan.targetId,
  expectedRevision:plan.revisionRowVersion,expectedRowVersion:plan.expectedRowVersion,
  beforeHash:await templatePolicyHash(plan.before),afterHash:await templatePolicyHash(plan.after)};
 if(!valid(reference))throw new Error('无法保留当前操作者的策略保存引用。');
 return reference;
}
export function readTemplatePolicyPending(context,storage){
 try{storage??=globalThis.sessionStorage;const r=JSON.parse(storage?.getItem(key(context))||'null');return valid(r)&&inScope(context,r)?r:null;}catch{return null;}
}
export function persistTemplatePolicyPending(context,reference,storage){
 try{
  storage??=globalThis.sessionStorage;
  if(!valid(reference)||!inScope(context,reference)||!storage)return false;
  const text=JSON.stringify(reference),previous=storage.getItem(key(context));
  if(previous&&previous!==text)return false;
  storage.setItem(key(context),text);return storage.getItem(key(context))===text;
 }catch{return false;}
}
export function clearTemplatePolicyPending(context,reference,storage){
 try{storage??=globalThis.sessionStorage;if(canonical(readTemplatePolicyPending(context,storage))===canonical(reference))storage.removeItem(key(context));}catch{/* A remaining reference must be reconciled again. */}
}
export async function classifyTemplatePolicyPending(reference,revisionRowVersion,target,rowVersion){
 if(!valid(reference)||!validVersion(revisionRowVersion)||!validVersion(rowVersion))throw new Error('核验返回的范围或版本无效。');
 if(BigInt(revisionRowVersion)<BigInt(reference.expectedRevision))return 'unknown';
 if(BigInt(revisionRowVersion)>BigInt(reference.expectedRevision)&&rowVersion===String(BigInt(reference.expectedRowVersion)+1n)&&await templatePolicyHash(target)===reference.afterHash)return 'confirmed';
 return BigInt(revisionRowVersion)>BigInt(reference.expectedRevision)?'advanced':'unknown';
}
