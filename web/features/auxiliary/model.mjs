import {monitoringProfile} from './monitoring.mjs';
import {createDataClient} from '../data/client.mjs';
import {uniqueSource,referenceKey,readingStatus,valueLabel} from '../data/model.mjs';
import {cardDefinitionForCategory} from './device-cards/definitions.mjs';
import {auxiliaryPointBudget} from './point-budget.mjs';
export const auxiliaryModules=Object.freeze([
  {id:'fire',label:'消防系统',icon:'fire',description:'探测器 · 手报 · 分区状态'},
  {id:'security',label:'安防系统',icon:'security',description:'门磁 · 入侵 · 防区状态'},
  {id:'monitoring',label:'在线监测',icon:'chart',description:'设备量测 · 在线状态'},
  {id:'environment',label:'环境监测',icon:'environment',description:'温湿度 · 空调 · 水浸'},
  {id:'lighting',label:'照明监视',icon:'lighting',description:'照明回路 · 开关状态'},
  {id:'water',label:'给排水',icon:'drop',description:'水位 · 水泵 · 排水状态'},
  {id:'power',label:'交直流电源',icon:'power',description:'电源设备 · 电压 · 电流'},
  {id:'general',label:'其他设备',icon:'devices',description:'通用及未映射类别'}
]);
const categoryIds=new Set(auxiliaryModules.map(module=>module.id));
// Categories are explicit engineering data; equipment names never classify devices.
export const moduleFor=device=>monitoringProfile(device.auxiliaryMonitoring?.profileId)?.module||cardDefinitionForCategory(device.category)?.module||(categoryIds.has(device.category)?device.category:'general');
export const modulesFor=devices=>auxiliaryModules.filter(module=>devices.some(device=>moduleFor(device)===module.id));
export const enabledModulesFor=directory=>directory.auxiliaryPresentation?.enabledModules ?? modulesFor(directory.equipment).map(module=>module.id);
export function slotRows(device,slots=device.slots){
  return slots.map(slot=>({device,slot,pointId:device.pointBindings.find(binding=>binding.slotId===slot.slotId)?.pointId || ''}));
}
export function visiblePointIds(rows){return [...new Set(rows.map(row=>row.pointId).filter(Boolean))].slice(0,32);}
export function slotReading(row,points,readings,preview=false){
  if(preview)return {value:'—',status:row.pointId?'草稿预览':'待绑定',tone:'unknown',state:null};
  if(!row.pointId)return {value:'—',status:'待绑定',tone:'unknown',state:null};
  const point=points instanceof Map?points.get(row.pointId):points.find(item=>item.pointId===row.pointId);
  if(!point)return {value:'—',status:'未同步 / 无可读来源',tone:'unknown',state:null};
  if(!point.canReadRealtime)return {value:'—',status:'无点值读取权限',tone:'unknown',state:null};
  const source=uniqueSource(point),reading=point.sourceStatus==='calculated'?readings[referenceKey({pointId:row.pointId})]:source?readings[referenceKey({nodeId:source.nodeId,pointId:row.pointId})]:null;
  const status=readingStatus(point,reading);
  return {value:valueLabel(reading?.state?.point?.value),status,tone:status==='当前有效'?'current':'unknown',state:reading?.state || null};
}
export function resolveVisiblePoints(projectId,revisionId,pointIds,signal,fetcher=globalThis.fetch){
  return resolvePointScope(projectId,revisionId,pointIds,signal,fetcher,auxiliaryPointBudget);
}
export function resolveSummaryPoints(projectId,revisionId,pointIds,signal,fetcher=globalThis.fetch){
  return resolvePointScope(projectId,revisionId,pointIds,signal,fetcher,40000);
}
async function resolvePointScope(projectId,revisionId,pointIds,signal,fetcher,budget){
  if(pointIds.length>budget || new Set(pointIds).size!==pointIds.length)throw new Error(`当前辅控视图最多读取 ${budget} 个不同测点，请按模块或设备分页查看。`);
  const client=createDataClient({projectId,purpose:'realtime'},fetcher),pending=[...pointIds],results=new Map();let failed=false;
  if(pointIds.length>32){
    const wanted=new Set(pointIds);let afterPointId='',exhausted=false,pageSize=400,scanned=0;
    // Each response is already filtered and reauthorized by the catalog API.
    // A bound also prevents a small view from walking an arbitrarily large project.
    while(scanned<budget&&wanted.size){
      signal?.throwIfAborted();
      const fields={projectId,expectedActiveRevisionId:revisionId,limit:Math.min(pageSize,budget-scanned),...(afterPointId?{afterPointId}:{})};
      let body;
      try {body=await client.points(fields,signal);}
      catch(error){
        if(fields.limit<=100||!['RUNTIME_CATALOG_QUERY_INVALID','RUNTIME_CATALOG_BUDGET_EXCEEDED'].includes(error.code))throw error;
        pageSize=100;
        continue;
      }
      scanned+=fields.limit;
      for(const point of body.points)if(wanted.delete(point.pointId))results.set(point.pointId,point);
      if(!body.nextAfterPointId){exhausted=true;break;}afterPointId=body.nextAfterPointId;
    }
    if(exhausted||!wanted.size)return pointIds.map(id=>results.get(id)).filter(Boolean);
    pending.splice(0,pending.length,...pointIds.filter(id=>wanted.has(id)));
  }
  await Promise.all(Array.from({length:Math.min(4,pending.length)},async()=>{
    while(pending.length && !failed && !signal?.aborted){const pointId=pending.shift();
      let body;try{body=await client.points({projectId,exactPointId:pointId,expectedActiveRevisionId:revisionId,limit:1},signal);}catch(error){failed=true;throw error;}
      if(body.points[0])results.set(pointId,body.points[0]);
    }
  }));
  return pointIds.map(id=>results.get(id)).filter(Boolean);
}
export function scopedAlarms(states,devices){
  const points=new Set(devices.flatMap(device=>device.pointBindings.map(binding=>binding.pointId)));
  return states.filter(record=>!['nodeConnectionLost','channelConnectionLost','crossPoint'].includes(record.rule.kind) && points.has(record.rule.pointId) && (record.state.active || record.state.occurrenceId && !record.state.acknowledged));
}
