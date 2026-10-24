import {templatePolicyReuseFixture} from './template-policy-reuse.mjs';
export function templatePolicyDistributionFixture(count=3){
 const f=templatePolicyReuseFixture(),devices=[f.device],extra=[];f.device.name='目标1';
 for(let i=2;i<=count;i++){
  const d=structuredClone(f.device),p=structuredClone(f.state.point);d.equipmentId='target-'+i;d.name='目标'+i;
  d.slots[0].slotId='target-slot-'+i;d.pointBindings[0]={bindingId:'target-link-'+i,slotId:d.slots[0].slotId,pointId:'target-point-'+i};d.cardTemplate.roles[0].slotId=d.slots[0].slotId;
  p.id='target-point-'+i;p.name='原目标点'+i;p.inputs[0]={...p.inputs[0],bindingId:'target-input-'+i,ioa:200+i};devices.push(d);extra.push(p);f.state.directory.equipment.push(d);
 }
 const allPoints=()=>[f.state.point,...extra,f.sourcePoint].sort((a,b)=>a.id.localeCompare(b.id));
 f.clients.points.list=async()=>structuredClone({revisionRowVersion:f.state.version,points:allPoints(),nextAfterPointId:null});
 f.clients.points.save=async(revision,expectedRev,candidate,editing)=>{
  const old=allPoints().find(p=>p.id===candidate.id);if(expectedRev!==f.state.version||old?.rowVersion!==candidate.rowVersion)throw Object.assign(Error('CAS conflict'),{status:409});
  f.state.writes.push({mode:'history',revision,expectedRev,candidate:structuredClone(candidate),editing});const next={...structuredClone(candidate),rowVersion:String(BigInt(candidate.rowVersion)+1n)};
  if(candidate.id===f.state.point.id)f.state.point=next;else extra[extra.findIndex(p=>p.id===candidate.id)]=next;
  f.state.version=String(BigInt(f.state.version)+1n);return structuredClone(next);
 };
 const alarmSave=f.clients.alarms.save;f.clients.alarms.save=async(rule,enabled,row,revision,...rest)=>{
  const current=f.state.rules.find(r=>r.rule.ruleId===rule.ruleId)?.rowVersion||'0';if(revision!==f.state.version||current!==row)throw Object.assign(Error('CAS conflict'),{status:409});return alarmSave(rule,enabled,row,revision,...rest);
 };
 const choices=devices.map((d,i)=>({equipmentId:d.equipmentId,replaceHistory:false,newRuleId:'distributed-'+(i+1)}));
 return {...f,devices,extra,allPoints,choices};
}
