import {createScadaRequester,ScadaApiError} from '../../shared/http/scada-http.mjs';
import {validId,validVersion} from './model.mjs';
const base='/api/v2/equipment/';
function checkProjectionDeadline(value){
  if(value==null||value==='')return;
  const until=typeof value==='string'&&value.endsWith('Z')?Date.parse(value):NaN;
  if(!Number.isFinite(until))throw new ScadaApiError(502,'设备目录授权期限无效。');
  if(until<=Date.now())throw new ScadaApiError(409,'设备目录授权已变化，请重新加载。');
}
export function createEquipmentScopeClient(context,fetcher=globalThis.fetch){
  const request=createScadaRequester(fetcher);
  const query=fields=>new URLSearchParams({projectId:context.projectId,...fields}).toString();
  function scoped(body){if(body?.schemaVersion!==2||body.projectId!==context.projectId)throw new ScadaApiError(502,'设备范围响应与当前工程不符。');return body;}
  const get=async(path,fields={},signal)=>scoped(await request(`${base}${path}?${query(fields)}`,{signal}));
  const write=async(path,fields,signal,method='POST')=>scoped(await request(base+path,{method,signal,headers:{'Content-Type':'application/json','X-CSRF-Token':context.csrfToken},body:JSON.stringify({schemaVersion:2,projectId:context.projectId,...fields})}));
  return {
    installation:signal=>get('scope-installation',{},signal),
    recoverInstallation:(publicationId,signal)=>write('scope-installation',{publicationId},signal),
    assignments:(fields={},signal)=>get('point-assignments',{revisionId:context.revisionId,...fields},signal),
    save:(changes,expectedRevisionRowVersion,operationId,signal)=>{
      if(!validVersion(expectedRevisionRowVersion)||!validId(operationId)||!Array.isArray(changes)||changes.length<1||changes.length>100)throw new ScadaApiError(400,'主归属请求或版本无效。');
      return write('point-assignments',{revisionId:context.revisionId,expectedRevisionRowVersion,operationId,changes},signal,'PUT');
    },
    plan:(expectedRevisionRowVersion,operationId,signal)=>write('scope-change-plans',{revisionId:context.revisionId,expectedRevisionRowVersion,operationId},signal),
    readPlan:(planId,signal)=>get('scope-change-plans',{planId},signal),
    confirm:(plan,operationId,signal)=>write('scope-change-confirmations',{planId:plan.planId,expectedPlanRowVersion:plan.rowVersion,contentSha256:plan.contentSha256,operationId},signal),
    operation:(operationId,signal)=>get('operations',{operationId},signal),
    catalog:(fields={},signal)=>get('catalog',{kind:'equipment',...fields},signal),
    detail:(equipmentId,signal)=>get('detail',{equipmentId},signal),
    async runtimePublished(signal,previous,onVersionChanged){
      if(previous?.projectId===context.projectId&&previous.projectionVersion){
        const status=await get('catalog',{kind:'equipment',ifProjectionVersion:previous.projectionVersion},signal);
        if(typeof status.unchanged!=='boolean'||typeof status.projectionValidUntil!=='string')throw new ScadaApiError(502,'设备目录版本响应无效。');
        if(status.unchanged){
          checkProjectionDeadline(status.projectionValidUntil);
          return previous.projectionValidUntil===status.projectionValidUntil?previous:{...previous,projectionValidUntil:status.projectionValidUntil};
        }
        onVersionChanged?.();
      }
      // The native renderer consumes an explicitly bounded read projection.
      // Never pass this object to the complete-directory configuration client.
      const stations=new Map(),areas=new Map(),equipment=new Map(),calculatedPoints=new Set();let cursor='',first,pageSize=200;
      for(let page=0;page<20;page++){
        const fields={kind:'equipment',limit:pageSize,...(cursor?{cursor}:{})};
        let value;
        try {value=await get('catalog',fields,signal);}
        catch(error){
          if(pageSize===100||error.code!=='EQUIPMENT_SCOPE_INVALID')throw error;
          pageSize=100;
          value=await get('catalog',{...fields,limit:pageSize},signal);
        }
        if(!validId(value.revisionId)||!validVersion(value.scopeGraphVersion)||!value.projectionOnly||!value.directory||!['stations','areas','equipment'].every(key=>Array.isArray(value.directory[key])))throw new ScadaApiError(502,'设备运行投影无效。');
        if(value.projectionVersion!==undefined&&!(typeof value.projectionVersion==='string'&&/^[a-f0-9]{64}$/.test(value.projectionVersion)))throw new ScadaApiError(502,'设备目录版本无效。');
        checkProjectionDeadline(value.projectionValidUntil);
        if(first&&(first.revisionId!==value.revisionId||first.scopeGraphVersion!==value.scopeGraphVersion||first.projectionVersion!==value.projectionVersion))throw new ScadaApiError(409,'设备安全版本已变化，请重新加载。');
        first ||= value;
        for(const id of value.calculatedPoints||[]){if(!validId(id))throw new ScadaApiError(502,'计算点身份无效。');calculatedPoints.add(id);}
        for(const [list,key,map]of[['stations','stationId',stations],['areas','areaId',areas],['equipment','equipmentId',equipment]])for(const item of value.directory[list]){if(!validId(item[key]))throw new ScadaApiError(502,'设备运行身份无效。');map.set(item[key],item);}
        if(equipment.size>2000)throw new ScadaApiError(503,'设备运行目录超过本轮浏览预算，请缩小范围。');
        cursor=value.nextCursor;if(!cursor)return {...first,projectionValidUntil:value.projectionValidUntil,calculatedPoints:[...calculatedPoints],directory:{...first.directory,stations:[...stations.values()],areas:[...areas.values()],equipment:[...equipment.values()]}};
      }
      throw new ScadaApiError(503,'设备运行目录超过本轮浏览预算，请缩小范围。');
    }
  };
}
const pendingKey=context=>`powercomm.equipment.scope.pending.v2:${context.projectId}:${context.revisionId||'iam'}:${context.actorUserId||context.actorId||'current'}`;
export function readScopePending(context,storage=globalThis.sessionStorage){try{const value=JSON.parse(storage?.getItem(pendingKey(context))||'null');return value&&validId(value.operationId)?value:null;}catch{return null;}}
export function saveScopePending(context,value,storage=globalThis.sessionStorage){try{if(storage?.getItem(pendingKey(context)))return false;storage?.setItem(pendingKey(context),JSON.stringify({operationId:value.operationId,kind:value.kind}));return !!storage?.getItem(pendingKey(context));}catch{return false;}}
export function clearScopePending(context,operationId,storage=globalThis.sessionStorage){if(readScopePending(context,storage)?.operationId===operationId)storage.removeItem(pendingKey(context));}
export function newScopeOperation(){return `scope-${globalThis.crypto.randomUUID()}`;}
