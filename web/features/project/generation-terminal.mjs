// The protocol adapter is intentionally injected: this coordinator is not
// connected to the production page until the matching server transaction and
// recovery fence are available.
import {readPendingWrite,rememberPendingWrite,clearPendingWrite,withPendingWriteLock} from './pending-write.mjs';

const id = v => typeof v === 'string' && /^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$/.test(v);
const version = v => typeof v === 'string' && /^(0|[1-9][0-9]{0,19})$/.test(v) && BigInt(v) < 18446744073709551615n;
const resultVersion = v => typeof v === 'string' && /^(0|[1-9][0-9]{0,19})$/.test(v) && BigInt(v) <= 18446744073709551615n;
const digest = v => typeof v === 'string' && /^[a-f0-9]{64}$/.test(v);
const epoch = v => typeof v === 'string' && /^[A-Za-z0-9_-]{43}$/.test(v);
const proof = v => typeof v === 'string' && v.length >= 1 && v.length <= 2048 && /^[A-Za-z0-9_-]+$/.test(v);
const fields = ['projectId','revisionId','operationId','requestSha256','recoveryEpoch','expectedSetupRowVersion','expectedRevisionRowVersion'];
function validBinding(p) {
 return p?.schemaVersion === '1' && id(p.projectId) && id(p.revisionId) && id(p.operationId)
  && digest(p.requestSha256) && epoch(p.recoveryEpoch) && proof(p.freshnessProof)
  && version(p.expectedSetupRowVersion) && version(p.expectedRevisionRowVersion) && p.expectedRevisionRowVersion !== '0';
}
function matches(response, pending) {
 return response?.schemaVersion === '1' && fields.every(k => response[k] === pending[k]);
}
function validateState(response, pending) {
 if(!matches(response,pending)) throw Error('原操作绑定无法核验，结果仍待核查。');
 const noVersions = (response.setupRowVersion === undefined || response.setupRowVersion === '0')
   && (response.revisionRowVersion === undefined || response.revisionRowVersion === '0');
 const noRejection = response.rejectionCode === undefined || response.rejectionCode === '';
 if((response.state === 'registered' || response.state === 'sealed' || response.state === 'epoch_invalidated')
   && noVersions && noRejection) return response;
 if(response.state === 'rejected' && noVersions && typeof response.rejectionCode === 'string' && /^[A-Z][A-Z0-9_]{0,63}$/.test(response.rejectionCode)) return response;
 if(response.state === 'committed' && resultVersion(response.setupRowVersion) && resultVersion(response.revisionRowVersion)
   && noRejection
   && BigInt(response.setupRowVersion) === BigInt(pending.expectedSetupRowVersion)+1n
   && BigInt(response.revisionRowVersion) === BigInt(pending.expectedRevisionRowVersion)+1n) return response;
 throw Error('原操作终态无法核验，结果仍待核查。');
}

export function createGenerationTerminalCoordinator({projectId,actorUserId,api,storage=globalThis.localStorage,legacy=globalThis.sessionStorage,locks=globalThis.navigator?.locks,isCurrent=()=>true}) {
 const key=`generation-terminal:${projectId}`;
 const lock=fn=>withPendingWriteLock(key,fn,locks);
 function current() {if(!isCurrent()) throw Error('工程或会话已切换，操作结果待核查。');}
 function inspect() {
  if(!id(projectId)||!id(actorUserId)||!storage||!legacy) throw Error('操作保护不可用，未发送请求。');
  if(storage.getItem(key)===''||legacy.getItem(key)==='') throw Error('待核查操作记录无法验证。');
  const value=readPendingWrite(key,storage,legacy);
  if(value && (!validBinding(value.binding)||value.binding.projectId!==projectId||!id(value.actorUserId))) throw Error('待核查操作记录无法验证。');
  return value;
 }
 function owned() {const pending=inspect();if(!pending) throw Error('没有可核查的原操作。');if(pending.actorUserId!==actorUserId) throw Error('请由原账号核查此操作。');return pending;}
 function clear(pending) {current();clearPendingWrite(key,pending,storage,legacy);}
 async function start(request) {
  return lock(async()=>{
   current();if(inspect()) throw Error('已有待核查操作，请先核查原操作。');
   if(!request || request.projectId!==projectId || !id(request.revisionId) || Object.hasOwn(request,'operationId')
     || !version(request.expectedSetupRowVersion)||!version(request.expectedRevisionRowVersion)||request.expectedRevisionRowVersion==='0') throw Error('生成请求身份或版本无效。');
   const frozenRequest=JSON.parse(JSON.stringify(request));
   // Preparation does not register or execute a write. The server computes the
   // request digest and signs the binding for this session and recovery epoch.
   const binding=await api.prepare(frozenRequest);current();
   if(!validBinding(binding) || ['projectId','revisionId','expectedSetupRowVersion','expectedRevisionRowVersion'].some(k=>binding[k]!==frozenRequest[k])) throw Error('生成操作准备结果无法核验，未发送写入。');
   const pending={actorUserId,binding};rememberPendingWrite(key,pending,storage);current();
   const registered=validateState(await api.register(binding),binding);current();
   // Never infer registration from a missing/failed response or dispatch again
   // when recovering after the browser or network interrupted this method.
   if(registered.state!=='registered') throw Error('原操作不是可执行的登记状态，请核查终态。');
   const result=validateState(await api.execute({...frozenRequest,operationId:binding.operationId},binding),binding);current();
   if(result.state!=='committed') throw Error('生成结果待核查。');
   clear(pending);return result;
  });
 }
 async function recover({seal=false}={}) {
  return lock(async()=>{
   current();const pending=owned();
   // A 404 or a transport/auth failure is not evidence of non-execution.
   // Seal also handles a missing registration atomically; first querying for
   // it would leave a lost registration response impossible to resolve.
   const result=validateState(await (seal?api.seal(pending.binding):api.query(pending.binding)),pending.binding);current();
   if(result.state==='committed'||result.state==='sealed'||result.state==='rejected') clear(pending);
   // An epoch change prevents old requests but cannot reveal an operation that
   // committed after the backup and was lost during restore.
   return result;
  });
 }
 return {key,inspect,start,recover};
}
