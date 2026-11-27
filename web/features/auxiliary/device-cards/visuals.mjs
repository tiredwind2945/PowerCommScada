import {recognizePointName} from '../../../shared/point-recognition/index.mjs';
// This adapter only selects an existing static illustration. Recognition results
// never select measurement roles, Boolean polarity, motion or control behavior.
const visualIds=new Set(['air','fan','sensor','water','sf6','gasDensity','gasP20','smoke','manual','sounder','heat','gas','firePanel','infrared','door','fence','light','pump','level','oil','pd','ups','weather']);
const moduleIcons=Object.freeze({environment:'environment',fire:'fire',security:'security',lighting:'lighting',water:'drop',monitoring:'chart',power:'power',general:'devices'});
export function equipmentCardVisual(device,rows=[]){
 const match=recognizePointName({name:device.name}).device;
 if(match.status==='matched'&&visualIds.has(match.id))return {id:match.id,label:match.label,source:'name'};
 // A generic directory label may be supplemented by its own bound point names.
 // Conflicting/ambiguous names never resolve each other through majority voting.
 if(match.status==='unmatched'){
  const candidates=rows.filter(row=>row.pointId).map(row=>recognizePointName({name:row.pointName||row.label}).device);
  const found=candidates.filter(c=>c.status==='matched'),ids=new Set(found.map(c=>c.id));
  if(candidates.every(candidate=>candidate.status!=='ambiguous')&&ids.size===1&&visualIds.has(found[0].id)){
   const {id,label}=found[0];return {id,label,source:'pointName'};
  }
 }
 // Ambiguous/unknown names retain a module illustration, never a guessed type.
 return {id:'generic',icon:moduleIcons[device.category]||'devices',label:'模块通用图示',source:'module'};
}
