import {scopedLocations} from '../location-model.mjs';

// Tree shortcuts expose the same choices as the existing module location view.
export function homeLocationChoices(catalog,context){
 return scopedLocations(catalog,context).map(entry=>({screenId:entry.screenId,label:entry.name,disabled:entry.overBudget}))
  .sort((a,b)=>a.label.localeCompare(b.label,'zh-CN',{numeric:true})||a.screenId.localeCompare(b.screenId));
}
