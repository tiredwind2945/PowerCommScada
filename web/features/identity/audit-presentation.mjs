export function auditDisplayTime(value, offset = '+08:00') {
  if (!value || !Number.isFinite(Date.parse(value))) return '—';
  return new Date(Date.parse(value) + (offset === 'Z' ? 0 : 8 * 3600000)).toISOString().replace('T', ' ').replace(/\.000Z$/, '').replace(/Z$/, '');
}
const reasons = {admitted:'连接已接入', configuration_changed:'配置已变更', service_stopped:'服务已停止', AUTHENTICATION_ACCEPTED:'认证通过', INITIAL_ADMINISTRATOR_SETUP:'初始化管理员', SESSION_LOGOUT:'会话退出', PUBLICATION_TASK_CREATED:'发布任务已创建', SYSTEM_TASK_TRANSITION:'任务阶段变更',transport_disconnected:'连接已断开', transport_connected:'连接已建立', authenticated:'认证通过', authentication_failed:'认证失败', permission_denied:'权限不足', revision_mismatch:'版本不一致'};
export const auditReasonLabel = code => reasons[code] || code || '—';
export const auditModuleLabel = code => ({'integration.forward':'采集通信',equipment:'设备管理',forward:'采集通信', engineering:'工程配置', project:'工程管理', identity:'身份与权限', publication:'工程发布', diagnostics:'诊断维护', control:'控制操作'}[code] || code || '—');

// Connection observations describe an event, not a successful user operation.
export function auditOutcome(row) {
  if (row.action === 'forward.connection.observed') {
    const reason = row.context?.reasonCode;
    if (reason === 'transport_disconnected' || reason === 'service_stopped') return {label: '连接断开', tone: 'warning'};
    return {label: auditReasonLabel(reason) === '—' ? '状态事件' : auditReasonLabel(reason), tone: 'event'};
  }
  return {label: ({success:'成功', denied:'拒绝', failed:'失败', conflict:'冲突'})[row.outcome] || row.outcome, tone: row.outcome};
}
