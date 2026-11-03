import {createScadaRequester,ScadaApiError} from '../../shared/http/scada-http.mjs';
const id=v=>typeof v==='string'&&/^[A-Za-z0-9][A-Za-z0-9_.:-]{0,63}$/.test(v);
const version=v=>typeof v==='string'&&/^[1-9][0-9]{0,19}$/.test(v)&&BigInt(v)<18446744073709551615n;
export function validateInspectionTask(t,{projectId,actorUserId,taskId,revisionId}={}){
 if(!t||t.schemaVersion!==1||t.recordType!=='engineeringInspection'||t.projectId!==projectId||t.actorUserId!==actorUserId||t.taskId!==taskId||(revisionId&&t.revisionId!==revisionId)||!id(t.revisionId)||!id(t.taskId)||!version(t.rowVersion)||!version(t.setupRowVersion)||!version(t.revisionRowVersion)||!/^[a-f0-9]{64}$/.test(t.inputSha256)||t.generationEligible!==false||!['pending','completed','cancelled','failed'].includes(t.state)||!Number.isInteger(t.totalFiles)||t.totalFiles<1||t.totalFiles>160||!Array.isArray(t.reports)||t.reports.length>t.totalFiles)throw new ScadaApiError(502,'检查任务身份、版本或进度无法核验。');
 const semantic=t.validation!==undefined;
 if(semantic&&(t.validation?.profile!=='iec104-input-v1'||typeof t.validation.completed!=='boolean'||t.validation.completed!==(t.state==='completed')))throw new ScadaApiError(502,'检查类型或完成阶段无法核验。');
 if(BigInt(t.rowVersion)!==BigInt(t.reports.length+1+(t.validation?.completed?1:0)+(t.state==='cancelled'?1:0)))throw new ScadaApiError(502,'检查进度版本无法核验。');
 let rows=0,errors=0;const seen=new Set();
 for(const r of t.reports){if(!id(r.fileId)||seen.has(r.fileId)||!id(r.channelId)||typeof r.name!=='string'||r.name.length>256||typeof r.complete!=='boolean'||!Number.isInteger(r.rows)||r.rows<0||r.rows>100001||!Number.isInteger(r.errorCount)||r.errorCount<0||r.errorCount>1000000||!Array.isArray(r.issues)||r.issues.length!==Math.min(20,r.errorCount)||(!r.complete&&!r.errorCount))throw new ScadaApiError(502,'文件检查结果无法核验。');
  for(const e of r.issues)if(typeof e.message!=='string'||e.message.length>512||typeof e.code!=='string'||!Number.isInteger(e.row)||e.row<0||e.row>11001)throw new ScadaApiError(502,'文件问题记录无法核验。');
  seen.add(r.fileId);rows+=r.rows;errors+=r.errorCount;
 }
 if(rows!==t.rowCount||errors!==t.errorCount||rows>100001||(t.state==='pending'&&t.reports.length===t.totalFiles&&!semantic)||(t.state==='completed'&&t.reports.length!==t.totalFiles)||(t.state==='failed'?rows!==100001:rows>100000))throw new ScadaApiError(502,'检查计数无法核验。');
 return t;
}
export function createInspectionClient({projectId,revisionId,actorUserId,csrfToken,fetchImpl,isCurrent=()=>true}){
 const request=createScadaRequester(fetchImpl,{timeoutMs:240000});
 const check=(body,taskId)=>{if(!isCurrent())throw new ScadaApiError(0,'工程上下文已变化。');if(body?.schemaVersion!=='1'||body.projectId!==projectId)throw new ScadaApiError(502,'检查响应无法核验。');return validateInspectionTask(body.task,{projectId,revisionId,actorUserId,taskId});};
 const read=async taskId=>check(await request('/api/v1/engineering/inspection?'+new URLSearchParams({projectId,taskId})),taskId);
 const write=async(action,fields)=>{
  if(!isCurrent())throw new ScadaApiError(0,'工程上下文已变化。');
  // A failed write is never automatically retried. The UI retains taskId and
  // offers GET reconciliation before any further step or new task.
  const t=check(await request('/api/v1/engineering/inspection/'+action+'?'+new URLSearchParams({projectId}),{method:'POST',headers:{'Content-Type':'application/json','X-CSRF-Token':csrfToken},body:JSON.stringify({schemaVersion:'1',projectId,...fields})}),fields.taskId);
  if(action!=='start'&&BigInt(t.rowVersion)!==BigInt(fields.expectedTaskRowVersion)+1n)throw new ScadaApiError(502,'任务推进回执版本不连续，请核查原任务。');
  return t;
 };
 return {read,start:fields=>write('start',{revisionId,...fields}),step:(taskId,expectedTaskRowVersion)=>write('step',{taskId,expectedTaskRowVersion}),cancel:(taskId,expectedTaskRowVersion)=>write('cancel',{taskId,expectedTaskRowVersion})};
}
