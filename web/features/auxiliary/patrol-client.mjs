import {createScadaRequester,ScadaApiError} from '../../shared/http/scada-http.mjs';

const path='/api/v1/auxiliary/patrol';
export const patrolStatusLabels={pending:'等待巡视回传',succeeded:'巡视结果已回传',failed:'巡视失败',unknown:'结果未知'};
const validTime=value=>typeof value==='string'&&Number.isFinite(Date.parse(value));
const validRun=run=>run&&typeof run.operationId==='string'&&run.operationId.length>0&&
  Object.hasOwn(patrolStatusLabels,run.status)&&['manual','alarm'].includes(run.source)&&validTime(run.createdAt)&&
  (run.observedAt==null||validTime(run.observedAt))&&(run.value==null||Number.isFinite(run.value));

export function createPatrolClient({projectId,revisionId,equipmentId,csrfToken},fetcher=globalThis.fetch){
  const request=createScadaRequester(fetcher),scope={projectId,revisionId,equipmentId};
  return {
    async list(signal){
      const body=await request(`${path}?${new URLSearchParams(scope)}`,{signal});
      if(body?.schemaVersion!==1||typeof body.canRequest!=='boolean'||!Array.isArray(body.runs)||body.runs.some(run=>!validRun(run))||
        new Set(body.runs.map(run=>run.operationId)).size!==body.runs.length)throw new ScadaApiError(502,'巡视记录格式异常。');
      return body;
    },
    async start(operationId,signal){
      const body=await request(path,{method:'POST',signal,headers:{'Content-Type':'application/json','X-CSRF-Token':csrfToken},
        body:JSON.stringify({schemaVersion:1,...scope,operationId})});
      if(body?.schemaVersion!==1||!validRun(body.run)||body.run.operationId!==operationId)throw new ScadaApiError(502,'巡视回执待核验。');
      return body.run;
    },
  };
}
