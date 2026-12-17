import {protocolPhaseLabel} from './protocol-incidents.mjs';
export function auditDisplayTime(value, offset = '+08:00') {
  if (!value || !Number.isFinite(Date.parse(value))) return '—';
  return new Date(Date.parse(value) + (offset === 'Z' ? 0 : 8 * 3600000)).toISOString().replace('T', ' ').replace(/\.000Z$/, '').replace(/Z$/, '');
}
const reasons = {none:'无异常原因',invalid_argument:'参数无效',invalid_state:'状态不允许',queue_full:'队列已满',timeout:'超时',cancelled:'已取消',unsupported:'不支持',protocol_failure:'协议失败',resource_failure:'资源异常',internal_error:'内部异常',configuration_unverified:'配置状态待核验',sample_baseline:'采样基线',sample_change:'采样状态变化',sample_window:'采样窗口',sample_window_partial:'采样窗口结束片段',sample_expired:'采样已过期',sample_omitted:'本次采样缺失',counter_reset:'计数器重置',session_unavailable:'会话不可用',log_admission_rejected:'日志记录未受理',HTTP_SLOW_REQUEST:'请求处理较慢',AUTH_ORIGIN_REJECTED:'登录来源被拒绝', AUTH_SOURCE_REJECTED:'登录来源无法核验', AUTH_REQUEST_INVALID:'登录请求格式无效', AUTH_WORKER_REJECTED:'认证任务未受理', AUTH_WORKER_CAPACITY:'认证任务池已满', AUTH_WORKER_UNAVAILABLE:'认证任务池不可用', TASK_POOL_CAPACITY:'任务池已满', TASK_POOL_STOPPING:'任务池正在停止', admitted:'连接已接入', configuration_changed:'配置已变更', service_stopped:'服务已停止', AUTHENTICATION_ACCEPTED:'认证通过', INITIAL_ADMINISTRATOR_SETUP:'初始化管理员', SESSION_LOGOUT:'会话退出', PUBLICATION_TASK_CREATED:'发布任务已创建', SYSTEM_TASK_TRANSITION:'任务阶段变更',transport_disconnected:'连接已断开', transport_connected:'连接已建立', authenticated:'认证通过', authentication_failed:'认证失败', permission_denied:'权限不足', revision_mismatch:'版本不一致'};
export const auditReasonLabel = code => reasons[code] || code || '—';
export function auditDetailText(value,key){
  const fields={protocolEventKind:{channel:'通道状态',initialization:'启动总召（状态依据）',session:'协议连接',subscription:'报告订阅',request:'协议请求',diagnostic:'协议诊断',transport:'中心管理 TLS',capture:'记录边界',gap:'记录缺口'},effectCertainty:{none:'不适用',not_applied:'未产生作用',may_have_applied:'可能已产生作用',effect_observed:'已观测作用'},completionEvidence:{none:'无完成证据',state_observed:'状态观测',read_value_returned:'读取值已返回',local_model_updated:'本地模型已更新',protocol_submitted:'已提交协议栈',protocol_confirmed:'协议已确认',report_control_applied:'报告控制已应用'},counterBasis:{cumulative:'累计计数',delta:'窗口增量',none:'无有效计数'},observationCoverage:{sampled:'采样观测'},
    telemetryCoverage:{state:'仅状态',runtime:'基础运行计数',network:'网络与协议计数'},channelRole:{client:'客户端',server:'服务端',sender:'发送端',receiver:'接收端',other:'其他'},
    protocol:{tls:'管理 TLS',iec104:'IEC 104',iec61850:'IEC 61850',modbus:'Modbus',udp:'UDP',other:'其他'},
    lastErrorCode:{none:'无',invalid_argument:'参数无效',invalid_project:'配置无效',duplicate_id:'标识重复',reference_not_found:'引用缺失',address_conflict:'地址冲突',type_mismatch:'类型不匹配',mapping_cycle:'映射循环',invalid_state:'状态无效',queue_full:'队列已满',timeout:'超时',cancelled:'已取消',unsupported:'不支持',protocol_failure:'协议失败',resource_failure:'资源异常',internal_error:'内部异常',other:'其他'}};
  if(key==='phase')return protocolPhaseLabel(value)!==value?protocolPhaseLabel(value):auditReasonLabel(value);
  if(key==='fromState'||key==='toState'){const names={running:'运行中',connecting:'连接中',initializing:'初始化',starting:'启动中',stopped:'已停止',stopping:'停止中',disconnected:'已断开',error:'异常',unavailable:'不可用',unknown:'未知'};return Object.hasOwn(names,value)?names[value]:undefined;}
  const names=Object.hasOwn(fields,key)?fields[key]:null;return names&&Object.hasOwn(names,value)?names[value]:undefined;
}
export const auditModuleLabel = code => ({'integration.forward.protocol':'协议生命周期','integration.forward.network':'网络与协议观测','audit.retention':'日志归档维护', performance:'性能观测', 'security.authentication':'登录安全', 'integration.forward':'采集通信',equipment:'设备管理',forward:'采集通信', engineering:'工程配置', project:'工程管理', identity:'身份与权限', publication:'工程发布', diagnostics:'诊断维护', control:'控制操作'}[code] || code || '—');

// Connection observations describe an event, not a successful user operation.
export function auditOutcome(row) {
  if(row.moduleId==='integration.forward.protocol'){const phase=protocolPhaseLabel(row.details?.phase)||'协议事件';return {label:row.details?.effectCertainty==='may_have_applied'?`${phase}（作用结果待核验）`:phase,tone:row.details?.effectCertainty==='may_have_applied'||row.action==='protocol.event.problem'||row.action==='protocol.event.gap'?'warning':'event'};}
  if(row.action==='network.channel.unavailable')return {label:'观测不可用',tone:'warning'};
  if(row.action==='network.channel.problem')return {label:'通道观测异常',tone:'warning'};
  if(row.action==='network.channel.counter_reset')return {label:'计数器重置（采样）',tone:'warning'};
  if(row.action==='network.observation.gap')return {label:'日志记录缺口',tone:'warning'};
  if(row.action==='network.channel.window.warning')return {label:'窗口有异常',tone:'warning'};
  if(row.action==='network.channel.window')return {label:'窗口汇总',tone:'event'};
  if(row.action==='network.channel.observed'){const label=auditDetailText(row.details?.toState,'toState');return {label:label?`${label}（采样）`:'通道状态（采样）',tone:'event'};}
  if (row.action === 'forward.connection.observed') {
    const reason = row.context?.reasonCode;
    if (row.details?.phase==='disconnected' || reason === 'transport_disconnected' || reason === 'service_stopped') return {label: '连接断开', tone: 'warning'};
    return {label: auditReasonLabel(reason) === '—' ? '状态事件' : auditReasonLabel(reason), tone: 'event'};
  }
  if(row.action==='performance.http.window')return {label:'窗口汇总',tone:'event'};
  if(row.action==='performance.http.slow' && row.outcome==='success')return {label:'请求完成（较慢）',tone:'warning'};
  return {label: ({success:'成功', denied:'拒绝', failed:'失败', conflict:'冲突'})[row.outcome] || row.outcome, tone: row.outcome};
}
