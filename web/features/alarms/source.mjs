import {createEquipmentClient} from '../equipment/client.mjs';
import {createScadaPointClient} from '../../src/points/scada-client.mjs';
import {createScadaChannelClient} from '../../src/channels/scada-client.mjs';
import {validateClient} from '@powercomm/channel-ui/model';
import {createRule,integerKind,numericKind,ruleSchemaVersion} from './model.mjs';

// The production clients validate authorization responses, ordering and cursors.
// Stop after 40 pages (2,000 records), never infer a source from a partial scan.
export async function findRecord(read,collection,cursorKey,id,version,signal,allowMissing=false){
  let cursor='';
  for(let page=0;page<40;page++){
    signal?.throwIfAborted();
    const body=await read(cursor,signal);
    signal?.throwIfAborted();
    if(body.revisionRowVersion!==version)throw new Error('草稿版本已变化，请刷新规则后重试。');
    const found=body[collection].find(item=>item.id===id);
    if(found)return found;
    const next=body[cursorKey];
    if(next===null){if(allowMissing)return null;throw new Error('未找到获授权的点位或通道，请检查目录绑定与读取权限。');}
    if(typeof next!=='string'||next<=cursor)throw new Error('来源分页异常，已停止读取。');
    cursor=next;
  }
  throw new Error('来源查询超过 2,000 条扫描上限，请使用点表核对来源后手工配置。');
}
export function alarmKindsForSource(point,input){
  const kinds=['qualityAbnormal'];
  if(point.type==='single_point')kinds.unshift('booleanEquals');
  if(point.type==='double_point')kinds.unshift('doublePointEquals');
  // IEC 104 scaled integer values use explicit v2 integer conditions.
  if(point.type==='analog')kinds.unshift(...([11,12,35].includes(input.typeId)?['integerHigh','integerLow']:['analogHigh','analogLow']),'compound');
  return kinds;
}
export async function resolveAlarmSource(context,row,version,signal,clients={equipment:createEquipmentClient(context),points:createScadaPointClient(context),channels:createScadaChannelClient(context)}){
  signal?.throwIfAborted();
  const directory=await clients.equipment.draft(signal);signal?.throwIfAborted();
  if(directory.revisionRowVersion!==version)throw new Error('设备目录版本已变化，请刷新规则后重试。');
  const device=directory.directory.equipment.find(item=>item.equipmentId===row.equipmentId);
  const slot=device?.slots.find(item=>item.slotId===row.slotId);
  const binding=device?.pointBindings.find(item=>item.slotId===row.slotId);
  if(!slot||!row.pointId||binding?.pointId!==row.pointId)throw new Error('设备槽位绑定已变化或未绑定，请重新检查覆盖。');
  const point=await findRecord((cursor,signal)=>clients.points.list(context.revisionId,{afterPointId:cursor},signal),'points','nextAfterPointId',row.pointId,version,signal);
  if(!slot.allowedPointTypes.includes(point.type)||slot.unit&&slot.unit!==point.unit)throw new Error('逻辑点类型或单位与设备槽位不匹配，请先修正设备绑定。');
  const inputs=point.inputs.filter(input=>input.enabled);
  if(inputs.length!==1)throw new Error('自动带入要求唯一启用的 IEC 104 输入；无来源或多来源须先在点表中核对。');
  const input=inputs[0];
  const channel=await findRecord((cursor,signal)=>clients.channels.list(context.revisionId,cursor,signal),'channels','nextAfterChannelId',input.channelId,version,signal);
  if(channel.protocol!=='iec104'||!channel.enabled||!['采集','双向'].includes(channel.roleLabel)||channel.nodeId==='unassigned'||!channel.settings||validateClient(channel.settings))throw new Error('来源须为已分配节点、启用且配置有效的 IEC 104 采集通道。');
  return {pointId:point.id,bindingId:input.bindingId,channelId:channel.id,nodeId:channel.nodeId,kinds:alarmKindsForSource(point,input),label:`${device.name} / ${slot.name} / ${point.name}${point.unit?`（${point.unit}）`:''}`};
}
export function createGuidedRule(context,source,ruleId){
  return {...createRule(context.projectId,context.revisionId),ruleId,pointId:source.pointId,bindingId:source.bindingId,channelId:source.channelId,nodeId:source.nodeId,kind:'',booleanValue:'',doublePointValue:''};
}
export function chooseGuidedKind(rule,kind){
  return {...rule,kind,schemaVersion:ruleSchemaVersion({...rule,kind}),booleanValue:kind==='booleanEquals'?'':true,doublePointValue:kind==='doublePointEquals'?'':'on',threshold:numericKind(kind)?'':0,hysteresis:0};
}
