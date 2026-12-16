import {stateLabels} from './model.mjs';

export const reasonLabels=Object.freeze({CONTROL_REQUIRED_INPUT_LOST:'必要输入失效，结果未知',CONTROL_FEEDBACK_PENDING:'协议回执已完成，等待独立反馈',CONTROL_SIMULATION_FEEDBACK_MATCHED:'模拟独立反馈条件已匹配（不证明现场设备动作）',CONTROL_PROTOCOL_FEEDBACK_MATCHED:'协议回执与独立反馈条件已匹配（不证明命令与设备动作的因果）',CONTROL_FEEDBACK_TIMEOUT:'反馈超时，结果未知',CONTROL_FEEDBACK_SOURCE_CHANGED:'反馈来源失效，结果未知',CONTROL_FEEDBACK_INPUT_UNSAFE:'反馈质量异常，结果未知',CONTROL_FEEDBACK_INPUT_LOST:'反馈输入丢失，结果未知',CONTROL_FEEDBACK_UNAVAILABLE:'反馈观测暂不可用',CONTROL_PERMISSIVE_UNAVAILABLE:'许可条件缺值、质量异常或已失效',CONTROL_REMOTE_REQUIRED:'设备不满足远方控制条件',CONTROL_MAINTENANCE_BLOCKED:'设备检修条件闭锁',CONTROL_FAULT_BLOCKED:'设备故障条件闭锁',CONTROL_PERMIT_BLOCKED:'设备许可条件不满足',CONTROL_SIMULATION_COMPLETED:'模拟执行完成',CONTROL_DISABLED:'控制能力未启用',CONTROL_TARGET_DISABLED:'此目标已停用',CONTROL_NODE_OFFLINE:'负责节点离线',CONTROL_INPUT_UNSAFE:'数据质量或时效尚不满足',CONTROL_STATE_UNAVAILABLE:'尚无有效运行观测',CONTROL_RUNTIME_UNAVAILABLE:'运行观测暂不可用',CONTROL_FORBIDDEN:'当前授权不足',CONTROL_APPROVER_FORBIDDEN:'审批者当前授权不足',CONTROL_EXPIRED:'命令已过期',CONTROL_REVISION_CHANGED:'运行版本已变化',CONTROL_SOURCE_CHANGED:'来源代次已变化',CONTROL_TARGET_CHANGED:'目标配置已变化',CONTROL_TARGET_BUSY:'同一目标仍有待查证命令',CONTROL_SIMULATION_UNSUPPORTED:'负责节点尚未启用模拟执行',CONTROL_PROTOCOL_UNSUPPORTED:'协议目标或节点尚未满足执行条件',CONTROL_DEVICE_OPERATIONS_UNAVAILABLE:'当前节点未开通此设备操作',CONTROL_SETPOINT_UNIT_REQUIRED:'需从已发布目标读取遥调工程单位',CONTROL_TARGET_UNIT_CONFLICT:'工程单位与当前发布目标不一致，请重新读取',CONTROL_PERSISTENCE_UNKNOWN:'持久化结果待查证',CONTROL_NOT_SENT:'本次命令尚未发送',CONTROL_ALREADY_DISPATCHED:'命令已进入发送过程'});

export function commandStatusLabel(command){
  if(command.status==='sent'&&command.reasonCode==='CONTROL_FEEDBACK_PENDING')return '协议回执已完成 · 待独立反馈';
  if(command.status==='protocol_completed'&&command.reasonCode==='CONTROL_PROTOCOL_FEEDBACK_MATCHED')return '协议已完成 · 独立反馈匹配';
  if(command.status==='protocol_completed'&&command.reasonCode==='CONTROL_SIMULATION_FEEDBACK_MATCHED')return '模拟已完成 · 独立反馈匹配';
  return stateLabels[command.status] || '未知阶段';
}
export const resultLabel=command=>command.reasonCode==='CONTROL_SIMULATION_COMPLETED'&&command.status!=='protocol_completed'?commandStatusLabel(command):reasonLabels[command.reasonCode] || commandStatusLabel(command);
export const executionModeLabel=target=>target?.executionMode!=='protocol'?'模拟执行':target.protocolControl?.selectBeforeExecute===false?'直控（不预置）':'预置后执行';
export const engineeringUnitLabel=target=>target?.operation?.unit||'';
export function feedbackPolicyLabel(target){
  const f=target.feedback;
  if(!f)return '未配置独立反馈';
  const p=f.predicate;
  if(!p)return `等待 ${f.pointId} = ${String(f.expectedValue)}，${f.timeoutMillis} 毫秒`;
  if(p.kind==='range'&&f.expectedSource==='parameter')return `等待独立反馈 ${f.pointId} 接近本次设定值（下偏差 ${p.minimum} / 上偏差 ${p.maximum}${engineeringUnitLabel(target)?' '+engineeringUnitLabel(target):''}），${f.timeoutMillis} 毫秒`;
  return `等待独立反馈 ${f.pointId} 满足目标条件，${f.timeoutMillis} 毫秒`;
}
export const feedbackResultNotice=target=>target.feedback?(target.executionMode==='protocol'?'协议回执完成后仍须等待独立实时反馈。匹配仅表示点状态满足预期，不证明命令与设备动作的因果。':'模拟执行后等待独立实时反馈。匹配不证明现场设备动作。'):'未配置独立反馈，协议完成不代表设备动作已确认。';
