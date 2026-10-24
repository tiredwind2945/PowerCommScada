import {templatePolicyFixture} from './template-policy.mjs';
import {createRule} from '../../web/features/alarms/model.mjs';
import {defaultHistoryPolicy} from '../../web/shared/point-ui/model.mjs';
export function templatePolicyReuseFixture(){
 const f=templatePolicyFixture(),sourceDevice=structuredClone(f.device),sourcePoint=structuredClone(f.state.point);
 sourceDevice.equipmentId='source-device';sourceDevice.name='已配置水浸设备';sourceDevice.slots[0].slotId='source-slot';sourceDevice.pointBindings[0]={bindingId:'source-directory-binding',slotId:'source-slot',pointId:'source-point'};
 sourceDevice.cardTemplate.roles[0]={roleId:'alarm',slotId:'source-slot',activeValue:true};
 sourcePoint.id='source-point';sourcePoint.name='来源保留点';sourcePoint.rowVersion='3';sourcePoint.inputs[0]={...sourcePoint.inputs[0],bindingId:'source-input-binding',ioa:201};sourcePoint.historyPolicy={...defaultHistoryPolicy(),periodicMillis:1000,inputSource:'events'};
 const sourceRule={...createRule(f.context.projectId,f.context.revisionId),schemaVersion:3,nodeId:'node-1',ruleId:'source-alarm',pointId:sourcePoint.id,bindingId:'source-input-binding',channelId:'input',severity:'major',guidance:'按流程核对来源设备',activationDelayMillis:500};
 f.state.rules=[{rule:sourceRule,enabled:true,rowVersion:'4'}];f.state.directory.equipment.push(sourceDevice);
 f.clients.points.list=async()=>structuredClone({revisionRowVersion:f.state.version,points:[f.state.point,sourcePoint].sort((a,b)=>a.id.localeCompare(b.id)),nextAfterPointId:null});
 return {...f,sourceDevice,sourcePoint,sourceRule};
}
