import {validStateSemantics,validatePoint} from '../../shared/point-ui/model.mjs';
import {pointView} from '../points/scada-client.mjs';
const version=value=>typeof value==='string'&&/^[1-9][0-9]{0,19}$/.test(value)&&BigInt(value)<18446744073709551615n;
export const stateCategories=['fault','alarm','disconnect','action','switch_position'];
const sameInputs=(a,b)=>Array.isArray(a)&&Array.isArray(b)&&a.length===b.length&&JSON.stringify(a.map(({bindingId,channelId,ioa,typeId,enabled})=>({bindingId,channelId,ioa,typeId,enabled})).sort((x,y)=>x.bindingId.localeCompare(y.bindingId)))===JSON.stringify(b.map(({bindingId,channelId,ioa,typeId,enabled})=>({bindingId,channelId,ioa,typeId,enabled})).sort((x,y)=>x.bindingId.localeCompare(y.bindingId)));
export const mappingOf=c=>({schemaVersion:1,origin:'default',category:c.category,ruleVersion:c.ruleVersion,falseText:c.falseText,trueText:c.trueText});
export function candidateMatchesPoint(candidate,point){
 const p=candidate?.plannedPoint,c=candidate?.stateDefaultCandidate;
 return !!c&&c.origin==='default'&&validStateSemantics(mappingOf(c))&&!!p&&p.type==='single_point'&&point?.type==='single_point'&&candidate.pointId===point.id&&p.name===point.name&&point.stateSemantics===null&&sameInputs(p.iec104Inputs,point.inputs);
}
export function stateDefaultsPageView(body,fields){
 const count=body?.totalCount,size=fields.limit,pages=Math.max(1,Math.ceil(count/size)),number=fields.page==='last'?pages:Math.min(fields.page,pages);
 if(body?.schemaVersion!=='1'||body.projectId!==fields.projectId||body.revisionId!==fields.revisionId
  ||!version(body.revisionRowVersion)||body.revisionRowVersion!==fields.expectedRevisionRowVersion
  ||!version(body.setupRowVersion)||body.setupRowVersion!==fields.expectedSetupRowVersion
  ||typeof body.previewSha256!=='string'||!/^[a-f0-9]{64}$/.test(body.previewSha256)
  ||fields.expectedPreviewSha256&&body.previewSha256!==fields.expectedPreviewSha256
  ||!Number.isSafeInteger(count)||count<0||count>200000||body.pageSize!==size||body.pageNumber!==number||body.totalPages!==pages
  ||!body.filter||['channelId','category','text'].some(key=>body.filter[key]!==fields[key])
  ||!Array.isArray(body.rows)||body.rows.length!==Math.min(size,Math.max(0,count-(number-1)*size)))return null;
 let previous='';const rows=[];
 for(const row of body.rows){
  const p=row?.point,c=row?.candidate;if(!p||p.schemaVersion!=='1'||p.projectId!==fields.projectId||p.revisionId!==fields.revisionId||!version(p.rowVersion))return null;
  const point=pointView(p);
  if(validatePoint(point,{allowEmptyInputs:true})||point.id<=previous||!candidateMatchesPoint(c,point)
   ||!stateCategories.includes(c.stateDefaultCandidate.category)
   ||!Array.isArray(c.stateDefaultCandidate.evidence)||c.stateDefaultCandidate.evidence.length>32||c.stateDefaultCandidate.evidence.some(e=>typeof e!=='string'||e.length>128)
   ||fields.category&&c.stateDefaultCandidate.category!==fields.category
   ||fields.channelId&&!point.inputs.some(i=>i.channelId===fields.channelId)
   ||fields.text&&!point.name.toLowerCase().includes(fields.text.toLowerCase())&&!point.id.toLowerCase().includes(fields.text.toLowerCase()))return null;
  previous=point.id;rows.push({point,candidate:c});
 }
 return {...body,rows};
}
