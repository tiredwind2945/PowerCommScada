import {formatBeijingPointTime, pageReferences, readingStatus, valueLabel} from '../data/model.mjs';

const engineeringNumber=new Intl.NumberFormat('zh-CN',{maximumSignificantDigits:6,useGrouping:false});
export const displayPointUnit=unit=>unit?.replace(/^\s*单位\s*[:：]\s*/, '').trim()||'';

// The draft is not authority for a running source. Resolve the current
// published catalog first, then query only the authorized sources it supplies.
export async function resolvePublishedPoints(client,{projectId,revisionId,points,afterPointId=''},signal){
  if(!revisionId||!points.length)return [];
  const wanted=new Map(points.map(point=>[point.id,point]));
  const last=points.at(-1).id, resolved=new Map();
  const accept=point=>{const draft=wanted.get(point.pointId);
    if(draft&&point.metadataRevisionId===revisionId&&!point.metadataUnavailable&&point.valueKind===draft.type)resolved.set(point.pointId,point);};
  let after=afterPointId;
  // Bound work when a draft and a published revision differ substantially.
  for(let batch=0;batch<4;batch++){
    const page=await client.points({projectId,expectedActiveRevisionId:revisionId,afterPointId:after,limit:100},signal);
    for(const point of page.points)accept(point);
    const end=page.points.at(-1)?.pointId;
    if(!page.nextAfterPointId||!end||end>=last)break;
    after=page.nextAfterPointId;
  }
  // A filtered draft page can be sparse in the published ID order. Resolve
  // missing IDs exactly with bounded concurrency, not an unbounded scan.
  const missing=points.filter(point=>!resolved.has(point.id));let index=0;
  await Promise.all(Array.from({length:Math.min(4,missing.length)},async()=>{
    while(index<missing.length){const point=missing[index++];
      const page=await client.points({projectId,expectedActiveRevisionId:revisionId,exactPointId:point.id,limit:1},signal);
      for(const item of page.points)accept(item);
    }
  }));
  return [...resolved.values()];
}
export async function loadPublishedReadings(client,{revisionId,metadata},signal){
  const refs=pageReferences(metadata), result={};
  for(let offset=0;offset<refs.length;offset+=32){
    const subset=refs.slice(offset,offset+32);
    const readings=await client.pointSet(subset,revisionId,metadata,signal);
    for(const item of readings.points){const point=metadata.find(value=>value.pointId===item.pointId);
      const state=item.state, status=readingStatus(point,{confirmed:true,state});
      const current=state&&state.configRevision===revisionId&&item.availability==='current';
      const value=current?(state.point.value.kind==='singlePoint'?(state.point.value.value?'1':'0'):valueLabel(state.point.value)):'—';
      const displayValue=current&&point.valueKind==='analog'&&state.point.value.kind==='float64'
        ?engineeringNumber.format(state.point.value.value):value;
      result[item.pointId]={status,value,displayValue,unit:current?point.unit:'',received:state?formatBeijingPointTime(state.point.receivedTime):''};
    }
  }
  return result;
}
