import {createLocalForwardClient,LocalForwardError} from '../project/local-forward-client.mjs';
import {maintenancePointKind,maintenancePointKinds,nextPointAddresses,pointAddressGroup} from './point-entry.mjs';
import {reviewLocalPublication} from '../project/local-publication-review.mjs';
const nodeId='local-node';
const abort=signal=>{if(signal?.aborted)throw new DOMException('已取消读取','AbortError');};
const conflict=()=>new LocalForwardError('配置已变化，请重新读取后操作。',{status:409,code:'GENERATION_CONFLICT'});
const pointGroup=pointAddressGroup;
export function insertLocalPoint(configuration,point,referenceId){
 const inputs=point?.inputs,ref=configuration.points.find(p=>p.id===referenceId);
 if(!ref||!Array.isArray(inputs)||inputs.length!==1||ref.channelId!==inputs[0].channelId||ref.type!==point.type||configuration.points.some(p=>p.id===point.id))throw conflict();
 if(!Number.isInteger(ref.address)||ref.address<0||ref.address>=0xffffff||inputs[0].ioa!==ref.address+1)throw Error('参考点地址已变化或达到上限，请重新读取。');
 const sameChannel=configuration.points.filter(p=>p.channelId===ref.channelId);
 if(sameChannel.some(p=>!Number.isSafeInteger(p.sourceOrder)||p.sourceOrder<1||!Number.isSafeInteger(p.sourceSheetOrder)||p.sourceSheetOrder<1||typeof p.sourceSheet!=='string'))throw Error('当前通道部分点缺少原始顺序，无法安全插入；请重新导入并核对点表。');
 if(ref.sourceOrder>=2147483647)throw Error('参考点序号达到上限，无法插入。');
 const group=pointGroup(ref.type),later=p=>p.sourceSheetOrder>ref.sourceSheetOrder||p.sourceSheetOrder===ref.sourceSheetOrder&&p.sourceOrder>ref.sourceOrder;
 if(sameChannel.some(p=>(p.sourceSheetOrder===ref.sourceSheetOrder&&p.sourceOrder>ref.sourceOrder&&p.sourceOrder>=2147483647)||(pointGroup(p.type)===group&&later(p)&&(!Number.isInteger(p.address)||p.address>=0xffffff))))throw Error('后续点序号或采集地址达到上限，无法插入。');
 const next={id:point.id,channelId:ref.channelId,name:point.name,type:point.type,address:inputs[0].ioa,typeId:inputs[0].typeId,unit:point.unit,enabled:inputs[0].enabled,sourceSheet:ref.sourceSheet,sourceSheetOrder:ref.sourceSheetOrder,sourceOrder:ref.sourceOrder+1};
 const points=configuration.points.map(p=>p.channelId!==ref.channelId?p:{...p,...(p.sourceSheetOrder===ref.sourceSheetOrder&&p.sourceOrder>ref.sourceOrder?{sourceOrder:p.sourceOrder+1}:{}),...(pointGroup(p.type)===group&&later(p)?{address:p.address+1}:{})});
 points.push(next);
 const occupied=new Set();
 for(const p of points)if(p.channelId===ref.channelId&&pointGroup(p.type)===group){if(occupied.has(p.address))throw Error(`顺延后采集地址 ${p.address} 冲突，请核对设备点表。`);occupied.add(p.address);}
 return {...configuration,points};
}
export function createLocalPointClient({csrfToken,pointStage},fetchImpl) {
 const local=createLocalForwardClient({csrfToken,fetchImpl});
 const read=async signal=>{abort(signal);const result=await local.read();abort(signal);return result;};
 const current=signal=>pointStage?.current?.candidate?(abort(signal),pointStage.current.candidate):read(signal);
 const stage=(base,configuration)=>{
   pointStage.current.candidate={...base,configuration};
   pointStage.current.original??=base.configuration;
   pointStage.current.onChange(true);
 };
 const pointView=(point,generation)=>({id:point.id,name:point.name,type:point.type,unit:point.unit||'',mmsReference:point.mmsReference,sourceOrder:point.sourceOrder,sourceSheet:point.sourceSheet,rowVersion:generation,inputs:point.mmsReference?[]:[{bindingId:point.id,channelId:point.channelId,ioa:point.address,typeId:point.typeId,enabled:point.enabled??true}],historyPolicy:null});
 async function page(_revision,{pageNumber=1,pageSize=50,channelId='',text='',kind='',measurementFamily=false,expectedRevisionRowVersion}={},signal){
   abort(signal);
   if(pointStage?.current?.candidate){
     const {generation,configuration}=pointStage.current.candidate;
     if(expectedRevisionRowVersion&&generation!==expectedRevisionRowVersion)throw conflict();
     const needle=text.trim().toLocaleLowerCase();
     const rows=configuration.points.filter(p=>(!channelId||p.channelId===channelId)&&
       (!kind||maintenancePointKind(p.type)===kind||measurementFamily&&kind==='measurement'&&p.type==='counter')&&
       (!needle||p.name.toLocaleLowerCase().includes(needle)||p.id.toLocaleLowerCase().includes(needle)))
       .sort((a,b)=>(a.sourceSheetOrder??Infinity)-(b.sourceSheetOrder??Infinity)||
         (a.sourceOrder??Infinity)-(b.sourceOrder??Infinity)||a.address-b.address||a.id.localeCompare(b.id));
     const totalPages=Math.max(1,Math.ceil(rows.length/pageSize)),actual=Math.min(totalPages,pageNumber),start=(actual-1)*pageSize;
     return {revisionRowVersion:generation,points:rows.slice(start,start+pageSize).map(p=>pointView(p,generation)),
       afterPointId:rows[start-1]?.id||'',nextAfterPointId:actual<totalPages?rows[start+pageSize-1].id:null,
       pageNumber:actual,pageSize,totalCount:rows.length,totalPages};
   }
   const s=await local.directory(signal);abort(signal);
   if(expectedRevisionRowVersion&&s.generation!==expectedRevisionRowVersion)throw conflict();
   if(kind&&!maintenancePointKinds.some(([key])=>key===kind))throw Error('点类型筛选无效。');
   const result=await local.catalog({generation:s.generation,sha256:s.sha256,limit:String(pageSize),pageNumber:String(pageNumber),channelId,q:text,kind:kind==='measurement'&&measurementFamily?'measurementFamily':kind,searchFields:'nameId'},signal);abort(signal);
   if(result.generation!==s.generation||result.sha256!==s.sha256)throw conflict();
   const data=result.catalog,totalPages=Math.max(1,Math.ceil(data?.count/pageSize));
   if(!data||!Number.isSafeInteger(data.count)||data.count<0||!Number.isSafeInteger(data.pageNumber)||data.pageNumber<1||data.pageNumber>totalPages||!Array.isArray(data.points)||data.points.length>pageSize||kind&&data.points.some(p=>maintenancePointKind(p.type)!==kind&&!(measurementFamily&&kind==='measurement'&&p.type==='counter'))||typeof data.afterPointId!=='string'||!(data.nextAfterPointId===null||typeof data.nextAfterPointId==='string'))throw Error('采集点表响应无效。');
   return {revisionRowVersion:s.generation,points:data.points.map(p=>pointView(p,s.generation)),afterPointId:data.afterPointId,nextAfterPointId:data.nextAfterPointId,pageNumber:data.pageNumber,pageSize,totalCount:data.count,totalPages};
 }
 async function get(_revision,id,signal){const s=await current(signal),point=s.configuration.points.find(p=>p.id===id);if(!point)throw new LocalForwardError('点位不存在。',{status:404,code:'POINT_NOT_FOUND'});return pointView(point,s.generation);}
 async function nextAddresses(expected,signal){const s=await current(signal);if(s.generation!==expected)throw conflict();return nextPointAddresses(s.configuration.points);}
 async function save(_revision,expected,point,editing,signal){
   const s=await current(signal);if(s.generation!==expected)throw conflict();
   if(!Array.isArray(point.inputs)||point.inputs.length!==1||point.historyPolicy!==null||point.stateSemantics!=null||point.sourceKind==='unbound')throw Error('本机点位仅支持一个采集来源，不支持历史或额外状态配置。');
   const old=s.configuration.points.find(p=>p.id===point.id),input=point.inputs[0];if(editing?!old:!!old)throw conflict();
   if(editing&&(point.type!==old.type||point.rowVersion!==expected))throw conflict();
   if(!s.configuration.channels.some(c=>c.id===input.channelId))throw Error('采集通道不存在。');
   const next={...(old||{}),id:point.id,channelId:input.channelId,name:point.name,type:point.type,address:input.ioa,typeId:input.typeId,unit:point.unit,enabled:input.enabled};
   if(old&&old.channelId!==next.channelId){delete next.sourceOrder;delete next.sourceSheet;delete next.sourceSheetOrder;}
   const points=editing?s.configuration.points.map(p=>p.id===next.id?next:p):[...s.configuration.points,next];
   if(pointStage){stage(s,{...s.configuration,points});return pointView(next,expected);}
   await local.saveAndPublish({...s.configuration,points},expected);abort(signal);const actual=await read(signal),stored=actual.configuration.points.find(p=>p.id===point.id);if(!stored)throw Error('保存后无法核验点位。');return pointView(stored,actual.generation);
 }
 async function remove(_revision,expected,point,signal){
   const s=await current(signal);if(s.generation!==expected||point.rowVersion!==expected)throw conflict();
   if(s.configuration.mappings.some(m=>m.pointId===point.id))throw new LocalForwardError('点位仍有关联的转发映射，请先移除映射。',{status:409,code:'DRAFT_POINT_REFERENCED'});
   if(!s.configuration.points.some(p=>p.id===point.id))throw conflict();
   const configuration={...s.configuration,points:s.configuration.points.filter(p=>p.id!==point.id)};
   if(pointStage){stage(s,configuration);return {deleted:true};}
   await local.saveAndPublish(configuration,expected);abort(signal);return {deleted:true};
 }
 async function insert(_revision,expected,point,referenceId,signal){
   const s=await current(signal);if(s.generation!==expected)throw conflict();
   if(!Array.isArray(point.inputs)||point.inputs.length!==1||point.historyPolicy!==null||point.stateSemantics!=null||point.sourceKind==='unbound')throw Error('本机点位仅支持一个采集来源，不支持历史或额外状态配置。');
   const candidate=insertLocalPoint(s.configuration,point,referenceId);
   if(pointStage){stage(s,candidate);return pointView(candidate.points.find(p=>p.id===point.id),expected);}
   const receipt=await local.saveAndPublish(candidate,expected);
   try{
     abort(signal);const actual=await read(signal),byId=new Map(actual.configuration.points.map(p=>[p.id,p]));
     if(byId.size!==candidate.points.length)throw Error('点数不一致。');
     for(const p of candidate.points){const found=byId.get(p.id);if(!found||p.address!==found.address||p.sourceOrder!==found.sourceOrder||p.sourceSheetOrder!==found.sourceSheetOrder||p.sourceSheet!==found.sourceSheet)throw Error('点位顺延不一致。');}
     if(!['running','degraded'].includes(receipt.runtimeState))throw new LocalForwardError('配置已保存，运行状态待核验。',{saved:true,unknown:true,code:'INSERT_RUNTIME_UNKNOWN'});
     return pointView(byId.get(point.id),actual.generation);
   }catch(error){if(error.name==='AbortError'||error.saved)throw error;throw new LocalForwardError('插入配置已保存，但重新读取失败；请刷新并核对顺延结果。',{saved:true,unknown:true,code:'INSERT_READBACK_UNKNOWN'});}
 }
 async function planPaste(expected,points,reference,signal){
   const snapshot=await current(signal);
   if(!pointStage||snapshot.generation!==expected)throw conflict();
   let configuration=snapshot.configuration,after=reference?.id;
   if(reference){
     for(const point of points){configuration=insertLocalPoint(configuration,point,after);after=point.id;}
   }else{
     const existing=configuration.points;
     const input=points[0]?.inputs[0],channelId=input?.channelId;
     if(!configuration.channels.some(row=>row.id===channelId))throw Error('采集通道已变化。');
     const currentRows=existing.filter(row=>row.channelId===channelId);
     const group=pointGroup(points[0].type);
     const used=new Set(currentRows.filter(row=>pointGroup(row.type)===group).map(row=>row.address));
     const orderable=currentRows.every(p=>Number.isSafeInteger(p.sourceSheetOrder)&&p.sourceSheetOrder>=1&&
       Number.isSafeInteger(p.sourceOrder)&&p.sourceOrder>=1&&typeof p.sourceSheet==='string');
     const last=orderable?currentRows.reduce((last,row)=>!last||row.sourceSheetOrder>last.sourceSheetOrder||
       row.sourceSheetOrder===last.sourceSheetOrder&&row.sourceOrder>last.sourceOrder?row:last,null):null;
     if((last?.sourceOrder||0)+points.length>2147483647)throw Error('点表序号已达到上限。');
     const added=points.map((point,index)=>{
       const binding=point.inputs[0];
       if(binding.channelId!==channelId||pointGroup(point.type)!==group||used.has(binding.ioa))
         throw Error(`“${point.name}”的设备点号冲突，未加入任何点。`);
       used.add(binding.ioa);
       return {id:point.id,channelId,name:point.name,type:point.type,address:binding.ioa,typeId:binding.typeId,
         unit:point.unit,enabled:true,...(orderable?{sourceSheet:last?.sourceSheet??'',sourceSheetOrder:last?.sourceSheetOrder??1,
           sourceOrder:(last?.sourceOrder||0)+index+1}:{})};
     });
     configuration={...configuration,points:[...existing,...added]};
   }
   return {snapshot,configuration};
 }
 async function savePaste(_revision,expected,points,reference,signal,preview){
   const fresh=await current(signal);
   if(!pointStage||fresh.generation!==expected||preview.snapshot.generation!==fresh.generation||
       fresh.sha256!==preview.snapshot.sha256||
       (pointStage.current.candidate&&preview.snapshot.configuration!==fresh.configuration))
     throw conflict();
   abort(signal);stage(fresh,preview.configuration);
   return {revisionRowVersion:expected,pointIds:points.map(point=>point.id)};
 }
 return {page,get,nextAddresses,save,insert,remove,planPaste,savePaste};
}

export async function publishLocalPointStage({csrfToken,pointStage}){
 const {candidate,original}=pointStage.current;
 if(!candidate||!original)throw Error('没有待生效的点位修改。');
 const local=createLocalForwardClient({csrfToken});
 await reviewLocalPublication(original,candidate.configuration);
 return local.saveAndPublish(candidate.configuration,candidate.generation);
}
