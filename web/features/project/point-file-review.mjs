import {ruleVersion} from '../../shared/point-recognition/index.mjs';

export const fileReviewSignature=file=>JSON.stringify([file.sha256,file.sheetName,file.headerRow,file.dataEndRow,file.autoRecognize,file.ioaStart,file.mapping,file.defaults,file.sheetReviews]);
export function validFileReviewEvidence(item){
 const r=item.review;if(r===undefined)return true;
 return r&&typeof r.ruleVersion==='string'&&Number.isInteger(r.rowCount)&&r.rowCount>=0&&r.rowCount<=10000
  &&Array.isArray(r.units)&&r.units.length<=64&&new Set(r.units.map(u=>u?.signalId)).size===r.units.length
  &&r.units.every(u=>u&&typeof u.signalId==='string'&&typeof u.label==='string'&&Number.isInteger(u.count)&&Number.isInteger(u.missing)&&u.missing>=0&&u.missing<=u.count&&u.count<=r.rowCount
   &&Array.isArray(u.examples)&&u.examples.length<=3&&u.examples.every(e=>e&&Number.isInteger(e.row)&&e.row>=1&&e.row<=11000&&typeof e.name==='string'&&e.name.length<=200));
}
export const unitSuggestions={temperature:['℃','°C','C'],humidity:['%'],sf6Concentration:['ppm'],oxygen:['%'],p20:['MPa','kPa','Pa'],relativePressure:['MPa','kPa','Pa'],pressure:['MPa','kPa','Pa'],density:['g/L'],level:['m','mm'],current:['A','mA'],voltage:['V','kV']};
export function reviewDraft(file,evidence){
 return evidence.map(item=>{
  const saved=file.sheetReviews?.find(r=>r.sheetName===item.sheetName);
  return {sheetName:item.sheetName,ruleVersion,units:structuredClone(saved?.units||[]),...(saved?.address?{address:{...saved.address}}:{})};
 });
}
export function validateFileReviews(reviews,evidence){
 if(!Array.isArray(reviews)||reviews.length>32||new Set(reviews.map(r=>r.sheetName)).size!==reviews.length)return '工作表核对范围无效。';
 for(const review of reviews){
  const sheet=evidence.find(e=>e.sheetName===review.sheetName);
  if(!sheet?.review||sheet.review.ruleVersion!==ruleVersion||review.ruleVersion!==ruleVersion)return '识别规则已变化，请重新检查点表。';
  if(review.units.length>64||new Set(review.units.map(u=>u.signalId)).size!==review.units.length)return '单位核对项重复或过多。';
  for(const u of review.units)if(!sheet.review.units.some(g=>g.signalId===u.signalId)||typeof u.unit!=='string'||!u.unit.trim()||u.unit!==u.unit.trim()||u.unit.length>64)return '请填写有效单位，或保持未确认。';
  const a=review.address;if(!a)continue;
  if(a.mode==='column'){
   if(!sheet.headers.some(h=>h.index===a.column)||!Number.isInteger(a.offset)||Math.abs(a.offset)>16777215)return '请选择地址列并填写整数偏移量。';
   for(const sample of sheet.sampleRows){const raw=sample.cells[a.column]?.trim();if(!/^\d+$/.test(raw||'')||Number(raw)+a.offset<0||Number(raw)+a.offset>16777215)return '地址样例不是整数或加偏移后超出 0～16777215。';}
  }else if(a.mode!=='sequence'||!Number.isInteger(a.start)||a.start<0||a.start+(sheet.review.rowCount||1)-1>16777215)return '顺序地址超出 0～16777215。';
 }
 return '';
}
export function previewReviewAddress(sample,address){
 if(!address)return sample.plannedIoa;
 if(address.mode==='column')return /^\d+$/.test(sample.cells[address.column]?.trim()||'')?Number(sample.cells[address.column])+address.offset:null;
 return null; // The server uses the full included-row sequence, never row-number arithmetic.
}
