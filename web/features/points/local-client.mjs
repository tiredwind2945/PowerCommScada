import {createLocalForwardClient,LocalForwardError} from '../project/local-forward-client.mjs';
const nodeId='local-node';
const abort=signal=>{if(signal?.aborted)throw new DOMException('已取消读取','AbortError');};
const conflict=()=>new LocalForwardError('配置已变化，请重新读取后操作。',{status:409,code:'GENERATION_CONFLICT'});
export function createLocalPointClient({csrfToken},fetchImpl) {
 const local=createLocalForwardClient({csrfToken,fetchImpl});
 const read=async signal=>{abort(signal);const result=await local.read();abort(signal);return result;};
 const pointView=(point,generation)=>({id:point.id,name:point.name,type:point.type,unit:point.unit||'',rowVersion:generation,inputs:[{bindingId:point.id,channelId:point.channelId,ioa:point.address,typeId:point.typeId,enabled:point.enabled??true}],historyPolicy:null});
 async function page(_revision,{pageNumber=1,pageSize=50,channelId='',text='',expectedRevisionRowVersion}={},signal){
   abort(signal);const s=await local.directory(signal);abort(signal);
   if(expectedRevisionRowVersion&&s.generation!==expectedRevisionRowVersion)throw conflict();
   const result=await local.catalog({generation:s.generation,sha256:s.sha256,limit:String(pageSize),pageNumber:String(pageNumber),channelId,q:text,searchFields:'nameId'},signal);abort(signal);
   if(result.generation!==s.generation||result.sha256!==s.sha256)throw conflict();
   const data=result.catalog,totalPages=Math.max(1,Math.ceil(data?.count/pageSize));
   if(!data||!Number.isSafeInteger(data.count)||data.count<0||!Number.isSafeInteger(data.pageNumber)||data.pageNumber<1||data.pageNumber>totalPages||!Array.isArray(data.points)||data.points.length>pageSize||typeof data.afterPointId!=='string'||!(data.nextAfterPointId===null||typeof data.nextAfterPointId==='string'))throw Error('采集点表响应无效。');
   return {revisionRowVersion:s.generation,points:data.points.map(p=>pointView(p,s.generation)),afterPointId:data.afterPointId,nextAfterPointId:data.nextAfterPointId,pageNumber:data.pageNumber,pageSize,totalCount:data.count,totalPages};
 }
 async function get(_revision,id,signal){const s=await read(signal),point=s.configuration.points.find(p=>p.id===id);if(!point)throw new LocalForwardError('点位不存在。',{status:404,code:'POINT_NOT_FOUND'});return pointView(point,s.generation);}
 async function save(_revision,expected,point,editing,signal){
   const s=await read(signal);if(s.generation!==expected)throw conflict();
   if(!Array.isArray(point.inputs)||point.inputs.length!==1||point.historyPolicy!==null||point.stateSemantics!=null||point.sourceKind==='unbound')throw Error('本机点位仅支持一个采集来源，不支持历史或额外状态配置。');
   const old=s.configuration.points.find(p=>p.id===point.id),input=point.inputs[0];if(editing?!old:!!old)throw conflict();
   if(editing&&(point.type!==old.type||point.rowVersion!==expected))throw conflict();
   if(!s.configuration.channels.some(c=>c.id===input.channelId))throw Error('采集通道不存在。');
   const next={...(old||{}),id:point.id,channelId:input.channelId,name:point.name,type:point.type,address:input.ioa,typeId:input.typeId,unit:point.unit,enabled:input.enabled};
   const points=editing?s.configuration.points.map(p=>p.id===next.id?next:p):[...s.configuration.points,next];
   await local.apply({...s.configuration,points},expected);abort(signal);const actual=await read(signal),stored=actual.configuration.points.find(p=>p.id===point.id);if(!stored)throw Error('保存后无法核验点位。');return pointView(stored,actual.generation);
 }
 async function remove(_revision,expected,point,signal){
   const s=await read(signal);if(s.generation!==expected||point.rowVersion!==expected)throw conflict();
   if(s.configuration.mappings.some(m=>m.pointId===point.id))throw new LocalForwardError('点位仍有关联的转发映射，请先移除映射。',{status:409,code:'DRAFT_POINT_REFERENCED'});
   if(!s.configuration.points.some(p=>p.id===point.id))throw conflict();
   await local.apply({...s.configuration,points:s.configuration.points.filter(p=>p.id!==point.id)},expected);abort(signal);return {deleted:true};
 }
 return {page,get,save,remove};
}
