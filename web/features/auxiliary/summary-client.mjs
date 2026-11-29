import {createScadaRequester} from '../../shared/http/scada-http.mjs';
import {uniqueSource} from '../data/model.mjs';

export const auxiliarySummaryBudget=40000;
// Split large devices as well as large directories. These are request labels,
// never new equipment identities or permission evidence.
export function summaryBatches(directory,points,pointIds){
 const metadata=new Map(points.map(point=>[point.pointId,point])),wanted=new Set(pointIds),parts=[],totals={},calculated=new Map();
 if(wanted.size>auxiliarySummaryBudget)throw Error('当前范围超过40000点，请按模块或区域查看。');
 for(const device of directory.equipment){
  const bound=[...new Set(device.pointBindings.map(binding=>binding.pointId).filter(Boolean))];
  if(!bound.some(id=>wanted.has(id)))continue;
  const references=[],calculatedIds=[];let unknown=0;
  for(const id of bound){
   const point=metadata.get(id);
   if(!wanted.has(id)||!point?.canReadRealtime){unknown++;continue;}
   if(point.sourceStatus==='calculated'){calculatedIds.push(id);continue;}
   const source=uniqueSource(point);
   if(source)references.push({nodeId:source.nodeId,pointId:id});
   else unknown++;
  }
  // An unbound configured slot must not become a healthy device.
  unknown+=device.slots.filter(slot=>!device.pointBindings.some(binding=>binding.slotId===slot.slotId)).length;
  const total={total:references.length+calculatedIds.length+unknown,current:0,unknown};
  totals[device.equipmentId]=total;
  for(const id of calculatedIds){
   if(!calculated.has(id))calculated.set(id,[]);
   calculated.get(id).push(total);
  }
  for(let offset=0;offset<references.length;offset+=128)parts.push({key:`g-${parts.length}`,equipmentId:device.equipmentId,points:references.slice(offset,offset+128)});
 }
 const batches=[];let batch=[],count=0;
 for(const part of parts){if(count+part.points.length>128||batch.length>=64){batches.push(batch);batch=[];count=0;}batch.push(part);count+=part.points.length;}
 if(batch.length)batches.push(batch);
 return {batches,totals,calculated};
}
export async function readAuxiliarySummary({projectId,revisionId,directory,points,pointIds,signal},fetcher=globalThis.fetch){
 const {batches,totals,calculated}=summaryBatches(directory,points,pointIds),request=createScadaRequester(fetcher,{timeoutMs:10000});
 // Sequential batches bound authentication work; a failed round never publishes a partial aggregate.
 for(const batch of batches){signal?.throwIfAborted();
  const query=new URLSearchParams({projectId,revisionId,groups:JSON.stringify(batch.map(({key,points})=>({key,points})))});
  const result=await request(`/api/v1/realtime/points/summary?${query}`,{signal});
  if(result?.schemaVersion!==1||result.projectId!==projectId||result.configRevision!==revisionId||!Array.isArray(result.groups)||result.groups.length!==batch.length)throw Error('点组摘要范围或版本不匹配。');
  const seen=new Set();
  for(const group of result.groups){const expected=batch.find(item=>item.key===group.key);
   if(!expected||seen.has(group.key)||group.total!==expected.points.length||!Number.isInteger(group.current)||!Number.isInteger(group.unknown)||group.current<0||group.unknown<0||group.current+group.unknown!==group.total)throw Error('点组摘要计数无效。');
   seen.add(group.key);totals[expected.equipmentId].current+=group.current;totals[expected.equipmentId].unknown+=group.unknown;
  }
 }
 const calculationStates=await readCalculatedAvailability(projectId,revisionId,[...calculated.keys()],signal,request);
 for(const [pointId,entry] of calculationStates){
  for(const total of calculated.get(pointId)){
   if(entry.current)total.current++;
   else total.unknown++;
  }
 }
 signal?.throwIfAborted();return totals;
}

export async function readCalculatedAvailability(projectId,revisionId,calculationIds,signal,request){
 const states=new Map();
 // The encoded query also has to fit even when all identifiers use punctuation.
 for(let offset=0;offset<calculationIds.length;offset+=64){
  signal?.throwIfAborted();
  const ids=calculationIds.slice(offset,offset+64),remaining=new Set(ids);
  const query=new URLSearchParams({projectId,revisionId,pointIds:JSON.stringify(ids)});
  const result=await request(`/api/v1/calculations/points/availability?${query}`,{signal});
  if(result?.schemaVersion!==1||result.projectId!==projectId||result.configRevision!==revisionId||!Array.isArray(result.points)||result.points.length!==ids.length)throw Error('计算点摘要范围或版本不匹配。');
  for(const entry of result.points){
   if(!entry||typeof entry.current!=='boolean'||!remaining.delete(entry.pointId))throw Error('计算点摘要内容无效。');
   states.set(entry.pointId,entry);
  }
 }
 return states;
}
