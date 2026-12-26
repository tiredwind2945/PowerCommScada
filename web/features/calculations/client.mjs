import {createScadaRequester, ScadaApiError} from '../../shared/http/scada-http.mjs';
import {validId, validVersion, validateConfiguration} from './model.mjs';
export function createCalculationClient(context,fetcher=globalThis.fetch){
  const request=createScadaRequester(fetcher);
  const query=extra=>new URLSearchParams({projectId:context.projectId,...extra});
  const fail=()=>{throw new ScadaApiError(502,'计算配置的范围、版本或凭证不匹配。');};
  function configuration(body){
    if(body?.schemaVersion!==1 || body.projectId!==context.projectId || body.revisionId!==context.revisionId || !validVersion(body.revisionRowVersion) || body.revisionRowVersion==='0' || !validVersion(body.configurationRowVersion) || !/^[0-9a-f]{64}$/.test(body.contentSha256) || body.configuration?.projectId!==context.projectId || body.configuration?.revisionId!==context.revisionId || validateConfiguration(body.configuration).length)fail();
    return body;
  }
  function receipt(body,operationId){
    if(body?.schemaVersion!==1 || body.projectId!==context.projectId || body.revisionId!==context.revisionId || body.operationId!==operationId || !validVersion(body.revisionRowVersion) || body.revisionRowVersion==='0' || !validVersion(body.configurationRowVersion) || body.configurationRowVersion==='0' || !/^[0-9a-f]{64}$/.test(body.contentSha256) || typeof body.replayed!=='boolean')fail();
    return body;
  }
  return {
    async draft(signal){return configuration(await request(`/api/v1/calculations/draft?${query({revisionId:context.revisionId})}`,{signal}));},
    async sources(afterPointId='',signal){const body=await request(`/api/v1/calculations/sources?${query({revisionId:context.revisionId,limit:'64',...(afterPointId?{afterPointId}:{})})}`,{signal});if(body?.projectId!==context.projectId || body.revisionId!==context.revisionId || !validVersion(body.revisionRowVersion) || !Array.isArray(body.points) || body.points.length>64 || typeof body.nextAfterPointId!=='string' || body.nextAfterPointId!==''&&!validId(body.nextAfterPointId))fail();return body;},
    async save(config,page,operationId,signal){const errors=validateConfiguration(config);if(errors.length)throw new ScadaApiError(400,errors[0]);return receipt(await request('/api/v1/calculations/draft',{method:'PUT',signal,headers:{'Content-Type':'application/json','X-CSRF-Token':context.csrfToken},body:JSON.stringify({schemaVersion:1,projectId:context.projectId,revisionId:context.revisionId,expectedRevisionRowVersion:page.revisionRowVersion,expectedConfigurationRowVersion:page.configurationRowVersion,operationId,configuration:config})}),operationId);},
    async operation(id,signal){return receipt(await request(`/api/v1/calculations/operations?${query({operationId:id})}`,{signal}),id);},
    async latest(pointId,signal){
      const body=await request(`/api/v1/calculations/point?${query({pointId})}`,{signal});
      if(body?.schemaVersion!==1||body.sourceKind!=='calculated'||body.projectId!==context.projectId||body.pointId!==pointId||!validId(body.configRevision))
        throw new ScadaApiError(502,'计算点的范围或版本不匹配。','CALCULATION_SCOPE_MISMATCH');
      return body;
    },
    async preview(config,signal){return request('/api/v1/calculations/preview',{method:'POST',signal,headers:{'Content-Type':'application/json','X-CSRF-Token':context.csrfToken},body:JSON.stringify({schemaVersion:1,projectId:context.projectId,revisionId:context.revisionId,configuration:config})});}
  };
}
