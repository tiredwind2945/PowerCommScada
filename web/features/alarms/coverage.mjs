import {slotAlarmRecommendations} from './recommendations.mjs';
// Coverage describes visible draft configuration, never runtime or compliance.
export const coverageLabels = Object.freeze({unboundRequired:'必需槽位未绑定',unboundOptional:'可选槽位未绑定',noSlots:'未定义槽位',unseen:'未见启用规则',disabled:'仅见停用规则',configured:'已见启用规则'});
export function equipmentAlarmCoverage(directory, records) {
  const byPoint=new Map();
  for(const record of records){if(['nodeConnectionLost','channelConnectionLost','crossPoint'].includes(record.rule.kind))continue;const list=byPoint.get(record.rule.pointId)||[];list.push(record);byPoint.set(record.rule.pointId,list);}
  return directory.equipment.flatMap(device=>{
    const bindings=new Map(device.pointBindings.map(binding=>[binding.slotId,binding]));
    return (device.slots.length?device.slots:[null]).map(slot=>{
      const pointId=slot?bindings.get(slot.slotId)?.pointId||'':'';
      const rules=byPoint.get(pointId)||[];
      const status=!slot?'noSlots':!pointId?(slot.required?'unboundRequired':'unboundOptional'):rules.some(record=>record.enabled)?'configured':rules.length?'disabled':'unseen';
      return {equipmentId:device.equipmentId,equipmentName:device.name,slotId:slot?.slotId||'',slotName:slot?.name||'',pointId,status,rules,recommendations:slotAlarmRecommendations(device,slot,rules)};
    });
  });
}
export async function loadAlarmCoverage(equipmentClient,alarmClient,revisionRowVersion,signal){
  const [equipment,alarms]=await Promise.all([equipmentClient.draft(signal),alarmClient.draft(signal)]);
  signal?.throwIfAborted();
  if(equipment.projectId!==alarms.projectId || equipment.revisionId!==alarms.revisionId || equipment.revisionRowVersion!==alarms.revisionRowVersion || alarms.revisionRowVersion!==revisionRowVersion){
    throw new Error('设备目录与告警规则的草稿版本已变化，请刷新规则后重新检查。');
  }
  return equipmentAlarmCoverage(equipment.directory,alarms.rules);
}
export function filterCoverage(rows,query='',status='all'){
  const text=query.trim().toLocaleLowerCase();
  return rows.filter(row=>(status==='all'||status==='suggestedMissing'&&row.recommendations?.items.some(item=>item.status!=='visible')||row.status===status)&&(!text||[row.equipmentId,row.equipmentName,row.slotId,row.slotName,row.pointId].some(value=>value.toLocaleLowerCase().includes(text))));
}
