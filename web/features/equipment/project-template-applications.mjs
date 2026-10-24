import {createScadaPointClient} from '../../src/points/scada-client.mjs';
import {findRecord} from '../alarms/source.mjs';
import {newStableId} from './model.mjs';
import {projectTemplateVersion} from './project-templates.mjs';
import {createAlarmClient} from '../alarms/client.mjs';
// Reads only the unchanged logical points. The server reconstructs every write
// from the pinned version and checks the point CAS again inside its transaction.
export async function prepareProjectTemplateApplications(plan,directory,context,expectedRevision,{signal,points=createScadaPointClient(context),alarms=createAlarmClient(context)}={}){
 if(plan.changes.length!==1)throw Error('同步建议原子保存每次只选择一台设备；多设备目录采用仍可单独进行。');
 const change=plan.changes[0],device=change.after,version=projectTemplateVersion(directory,device.projectTemplate),applications=[],summary=[];
 let existingAlarms=null;
 for(const suggestion of version.definition.suggestions){
  signal?.throwIfAborted();const mapping=device.projectTemplate.slots.find(m=>m.definitionId===suggestion.slotId),binding=device.pointBindings.find(b=>b.slotId===mapping?.slotId);
  if(!binding){summary.push({slotId:mapping?.slotId||'',status:'unbound',message:'角色未绑定，建议保持未应用'});continue;}
  const point=await findRecord((cursor,signal)=>points.list(context.revisionId,{afterPointId:cursor},signal),'points','nextAfterPointId',binding.pointId,expectedRevision,signal);
  for(const mode of ['alarm','history'])if(suggestion[mode]){
   if(mode==='alarm'){
    existingAlarms??=await alarms.draft(signal);
    if(existingAlarms.revisionRowVersion!==expectedRevision)throw Error('告警草稿版本已变化，请重新预览同步建议。');
    if(existingAlarms.rules.some(record=>record.rule.pointId===point.id)){summary.push({slotId:mapping.slotId,mode,status:'preserved',message:'已有告警策略保持；需调整时进入逐条策略编辑'});continue;}
   }
   if(mode==='history'&&point.historyPolicy){summary.push({slotId:mapping.slotId,mode,status:'preserved',message:'已有历史策略保持；需替换时进入逐条策略编辑'});continue;}
   applications.push({equipmentId:device.equipmentId,slotId:mapping.slotId,mode,targetId:mode==='history'?point.id:newStableId('tpl-alarm'),expectedPointRowVersion:point.rowVersion,replaceHistory:false});
   summary.push({slotId:mapping.slotId,pointId:point.id,mode,status:'selected',message:mode==='alarm'?'新建独立告警，默认停用':'采用尚未配置的历史建议'});
   if(applications.length>16)throw Error('单设备同步建议超过16项，请分次采用并逐条配置。');
  }
 }
 return {applications,summary};
}
