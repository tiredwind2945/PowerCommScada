import {createScadaRequester,ScadaApiError} from '../../src/common/scada-http.mjs';
import {createScadaPointClient} from '../../src/points/scada-client.mjs';
import {validId,validVersion,validateDirectory} from './model.mjs';
const exact=(value,fields)=>value && typeof value==='object' && !Array.isArray(value) && Object.keys(value).length===fields.length && fields.every(field=>Object.hasOwn(value,field));
const fail=message=>{throw new ScadaApiError(502,message);};
export function createEquipmentClient(context,fetcher=globalThis.fetch){
  const request=createScadaRequester(fetcher),points=createScadaPointClient(context,fetcher);
  const query=fields=>new URLSearchParams({projectId:context.projectId,...fields}).toString();
  function directory(body,draft){
    const fields=['schemaVersion','projectId','revisionId','revisionRowVersion','rowVersion','directory'];
    if(!draft && body && Object.hasOwn(body,'projectScheme'))fields.push('projectScheme');
    if(!exact(body,fields) || Object.hasOwn(body||{},'projectScheme') && !['auxiliary','central','forward','custom'].includes(body.projectScheme) || body.schemaVersion!==1 || body.projectId!==context.projectId || !validId(body.revisionId) || draft && body.revisionId!==context.revisionId || !validVersion(body.revisionRowVersion) || body.revisionRowVersion==='0' || !validVersion(body.rowVersion) || body.directory?.projectId!==context.projectId || validateDirectory(body.directory).length)fail('设备目录的范围、版本或内容不匹配。');
    return body;
  }
  function receipt(body,operationId){
    if(!exact(body,['schemaVersion','projectId','revisionId','operationId','directoryRowVersion','revisionRowVersion','contentSha256','replayed']) || body.schemaVersion!==1 || body.projectId!==context.projectId || body.revisionId!==context.revisionId || body.operationId!==operationId || !validVersion(body.directoryRowVersion) || body.directoryRowVersion==='0' || !validVersion(body.revisionRowVersion) || body.revisionRowVersion==='0' || typeof body.replayed!=='boolean' || typeof body.contentSha256!=='string' || !/^[0-9a-f]{64}$(?![\s\S])/.test(body.contentSha256))fail('设备保存凭证与操作范围不匹配，请按原操作查询。');
    return body;
  }
  return {
    async draft(signal){return directory(await request(`/api/v1/equipment/draft?${query({revisionId:context.revisionId})}`,{signal}),true);},
    async published(signal){return directory(await request(`/api/v1/equipment/published?${query({})}`,{signal}),false);},
    async points(afterPointId='',signal){return points.list(context.revisionId,{afterPointId},signal);},
    async save(value,expectedDirectoryRowVersion,expectedRevisionRowVersion,operationId,signal,templateApplications=[]){
      const errors=validateDirectory(value);if(errors.length)throw new ScadaApiError(400,errors[0]);
      if(value.projectId!==context.projectId || !validId(operationId) || !validVersion(expectedDirectoryRowVersion) || (!validVersion(expectedRevisionRowVersion) || expectedRevisionRowVersion==='0'))throw new ScadaApiError(400,'保存范围、操作 ID 或并发版本无效。');
      return receipt(await request('/api/v1/equipment/draft',{method:'PUT',signal,headers:{'Content-Type':'application/json','X-CSRF-Token':context.csrfToken},body:JSON.stringify({schemaVersion:1,projectId:context.projectId,revisionId:context.revisionId,expectedRevisionRowVersion,expectedDirectoryRowVersion,operationId,directory:value,...(templateApplications.length?{templateApplications}:{})})}),operationId);
    },
    async operation(operationId,signal){
      if(!validId(operationId))throw new ScadaApiError(400,'操作 ID 无效。');
      return receipt(await request(`/api/v1/equipment/operations?${query({operationId})}`,{signal}),operationId);
    }
  };
}
