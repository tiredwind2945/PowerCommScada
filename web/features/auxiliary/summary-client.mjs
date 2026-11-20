import {createScadaRequester} from '../../shared/http/scada-http.mjs';
import {uniqueSource} from '../data/model.mjs';

export const auxiliarySummaryBudget=40000;
// Split large devices as well as large directories. These are request labels,
// never new equipment identities or permission evidence.
export function summaryBatches(directory,points,pointIds){
 const metadata=new Map(points.map(point=>[point.pointId,point])),wanted=new Set(pointIds),parts=[],totals={};
 if(wanted.size>auxiliarySummaryBudget)throw Error('当前范围超过40000点，请按模块或区域查看。');
 for(const device of directory.equipment){
  const bound=[...new Set(device.pointBindings.map(binding=>binding.pointId).filter(Boolean))];
  if(!bound.some(id=>wanted.has(id)))continue;
  const references=[];let unknown=0;
  for(const id of bound){const point=metadata.get(id),source=point?.canReadRealtime&&uniqueSource(point);
   if(!wanted.has(id)||!source){unknown++;continue;}
   references.push({nodeId:source.nodeId,pointId:id});
  }
  // An unbound configured slot must not become a healthy device.
  unknown+=device.slots.filter(slot=>!device.pointBindings.some(binding=>binding.slotId===slot.slotId)).length;
  totals[device.equipmentId]={total:references.length+unknown,current:0,unknown};
  for(let offset=0;offset<references.length;offset+=128)parts.push({key:`g-${parts.length}`,equipmentId:device.equipmentId,points:references.slice(offset,offset+128)});
 }
 const batches=[];let batch=[],count=0;
 for(const part of parts){if(count+part.points.length>128||batch.length>=64){batches.push(batch);batch=[];count=0;}batch.push(part);count+=part.points.length;}
 if(batch.length)batches.push(batch);
 return {batches,totals};
}
export async function readAuxiliarySummary({projectId,revisionId,directory,points,pointIds,signal},fetcher=globalThis.fetch){
 const {batches,totals}=summaryBatches(directory,points,pointIds),request=createScadaRequester(fetcher,{timeoutMs:10000});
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
 signal?.throwIfAborted();return totals;
}
