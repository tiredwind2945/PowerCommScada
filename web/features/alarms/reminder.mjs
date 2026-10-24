// Ongoing current-state reminder, never a historical event/notification replay.
export function currentReminderCandidates(records){
 return (records||[]).filter(({state,rule,inhibitionStatus})=>(!rule?.inhibition||inhibitionStatus==='allowed')&&state.active&&!state.acknowledged&&state.occurrenceId&&state.synchronized&&!state.indeterminate&&state.shelvingActive!==true);
}
export function createCurrentReminder({intervalMillis=30000}={}){
 let previous=new Set(),lastSound=null;
 return {
  reset(){previous.clear();lastSound=null;},
  observe(records,now){
   if(!Number.isFinite(now)){this.reset();return {count:0,sound:false};}
   const candidates=currentReminderCandidates(records),keys=candidates.map(({rule,state})=>JSON.stringify([rule.projectId,rule.configRevision,rule.ruleId,state.occurrenceId]));
   const stable=keys.some(key=>previous.has(key));previous=new Set(keys);
   const sound=stable&&(lastSound===null||now-lastSound>=intervalMillis);
   if(lastSound!==null&&now<lastSound){lastSound=null;return {count:candidates.length,sound:false};}
   if(sound)lastSound=now;
   return {count:candidates.length,sound};
  }
 };
}
