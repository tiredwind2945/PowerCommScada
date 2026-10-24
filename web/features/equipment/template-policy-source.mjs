import {projectTemplateRoles,templateIdentity} from './project-templates.mjs';
import {createEquipmentClient} from './client.mjs';
import {createAlarmClient} from '../alarms/client.mjs';
import {createScadaPointClient} from '../../src/points/scada-client.mjs';
import {createScadaChannelClient} from '../../src/channels/scada-client.mjs';
import {findRecord,alarmKindsForSource} from '../alarms/source.mjs';
import {validateClient} from '@powercomm/channel-ui/model';
import {cardTemplateDefinition,templateDeviceErrors,compatibleTemplateSlot} from '../auxiliary/device-cards/template-model.mjs';

export function canonical(value){
  if(Array.isArray(value))return '['+value.map(canonical).join(',')+']';
  if(value&&typeof value==='object')return '{'+Object.keys(value).sort().map(key=>JSON.stringify(key)+':'+canonical(value[key])).join(',')+'}';
  return JSON.stringify(value);
}
export const templatePolicyScope=context=>canonical([context.projectId,context.revisionId,context.actorUserId,context.epoch,context.refreshVersion,context.visible]);
export function templatePolicyRoles(device,directory){
 if(device?.projectTemplate)return projectTemplateRoles(device,directory);
 const definition=device?.cardTemplate&&cardTemplateDefinition(device.cardTemplate.templateId,device.cardTemplate.version);
 if(!definition||templateDeviceErrors(device).length)return [];
 return device.cardTemplate.roles.map(pin=>{
  const role=definition.roles.find(role=>role.id===pin.roleId),slot=device.slots.find(s=>s.slotId===pin.slotId);
  return {...role,...pin,slot,pointId:device.pointBindings.find(b=>b.slotId===pin.slotId)?.pointId||''};
 });
}
export function templatePolicyPeers(directory,device,roleId){
 return directory.equipment.filter(d=>d.equipmentId!==device.equipmentId&&templateIdentity(d)?.templateId===templateIdentity(device)?.templateId&&templateIdentity(d)?.version===templateIdentity(device)?.version&&templatePolicyRoles(d,directory).some(r=>r.roleId===roleId&&r.pointId))
 .map(d=>({equipmentId:d.equipmentId,name:d.name}));
}
export function templatePolicyClients(context){
 return {equipment:createEquipmentClient(context),alarms:createAlarmClient(context),points:createScadaPointClient(context),channels:createScadaChannelClient(context)};
}
export async function readTemplatePolicySource(context,device,roleId,expectedRevision,signal,clients=templatePolicyClients(context)){
 signal?.throwIfAborted();
 const [directory,alarms]=await Promise.all([clients.equipment.draft(signal),clients.alarms.draft(signal)]);
 signal?.throwIfAborted();
 const version=directory.revisionRowVersion;
 if(expectedRevision&&version!==expectedRevision || alarms.revisionRowVersion!==version)throw new Error('工程草稿版本已变化，请先刷新设备目录。');
 const actual=directory.directory.equipment.find(item=>item.equipmentId===device.equipmentId);
 if(!actual||canonical(actual)!==canonical(device))throw new Error('设备或模板角色已变化，请刷新设备目录。');
 const role=templatePolicyRoles(actual,directory.directory).find(item=>item.roleId===roleId);
 if(!role||!role.slot||(!actual.projectTemplate&&!compatibleTemplateSlot(role,role.slot))||!role.pointId)throw new Error('角色未绑定或模板配置无效，请先保存角色与点位绑定。');
 const point=await findRecord((cursor,signal)=>clients.points.list(context.revisionId,{afterPointId:cursor},signal),'points','nextAfterPointId',role.pointId,version,signal);
 if(!role.slot.allowedPointTypes.includes(point.type)||role.slot.unit&&point.unit!==role.slot.unit)throw new Error('角色槽位与实际点类型或单位不一致。');
 const inputs=point.inputs.filter(input=>input.enabled);
 if(inputs.length!==1)throw new Error('此辅助入口要求唯一启用的IEC104来源，请先核对点表。');
 const input=inputs[0];
 const channel=await findRecord((cursor,signal)=>clients.channels.list(context.revisionId,cursor,signal),'channels','nextAfterChannelId',input.channelId,version,signal);
 if(channel.protocol!=='iec104'||!channel.enabled||!['采集','双向'].includes(channel.roleLabel)||channel.nodeId==='unassigned'||!channel.settings||validateClient(channel.settings))throw new Error('此辅助入口要求已分配节点且配置有效的IEC104采集通道。');
 // Recheck the common version after bounded point/channel reads.
 const [latestDirectory,latestAlarms]=await Promise.all([clients.equipment.draft(signal),clients.alarms.draft(signal)]);
 signal?.throwIfAborted();
 if(latestDirectory.revisionRowVersion!==version||latestAlarms.revisionRowVersion!==version||canonical(latestDirectory.directory.equipment.find(d=>d.equipmentId===device.equipmentId))!==canonical(actual)||canonical(latestAlarms.rules)!==canonical(alarms.rules))throw new Error('读取期间设备或策略已变化，请重新读取。');
 return {projectId:context.projectId,revisionId:context.revisionId,scope:templatePolicyScope(context),revisionRowVersion:version,directoryRowVersion:directory.rowVersion,
  device:structuredClone(actual),role:structuredClone(role),point:structuredClone(point),channel:structuredClone(channel),
  source:{pointId:point.id,bindingId:input.bindingId,channelId:input.channelId,nodeId:channel.nodeId,kinds:alarmKindsForSource(point,input)},
  peers:templatePolicyPeers(latestDirectory.directory,actual,roleId),rules:alarms.rules.filter(record=>record.rule.pointId===point.id),allRuleCount:alarms.rules.length};
}
export function templatePolicySourceKey(snapshot){
 return canonical({scope:snapshot.scope,revisionRowVersion:snapshot.revisionRowVersion,directoryRowVersion:snapshot.directoryRowVersion,
 device:snapshot.device,role:snapshot.role,point:snapshot.point,channel:snapshot.channel,source:snapshot.source,rules:snapshot.rules,allRuleCount:snapshot.allRuleCount});
}
