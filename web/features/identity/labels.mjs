export const permissionNames = {
  'workspace.ops.enter': '进入运行监控', 'workspace.engineering.enter': '进入工程配置', 'workspace.diagnostics.enter': '进入调试维护',
  'iam.user.reset_password': '重置临时口令', 'iam.member.manage': '管理工程成员', 'iam.session.read': '查看登录会话', 'iam.session.revoke': '退出登录会话', 'iam.role.read': '查看角色与范围', 'iam.system.read': '查看系统主体', 'iam.user.read': '查询用户', 'iam.user.manage': '管理用户', 'iam.role.manage': '管理角色与范围', 'iam.system.manage': '管理系统主体', 'iam.import': '导入身份', 'iam.export': '导出身份',
  'identity.password.change_self': '修改自己的密码', 'audit.read': '查询审计', 'audit.export': '导出审计', 'audit.instance.read': '查询系统与安全日志', 'audit.instance.export': '导出系统与安全日志',
  'equipment.read': '查看设备', 'equipment.edit': '编辑设备', 'project.structure.edit': '编辑工程结构', 'project.read': '查询工程', 'project.edit': '编辑工程', 'project.validate': '校验工程', 'project.publish': '发布工程', 'project.rollback': '回滚工程', 'project.activate': '激活工程', 'project.import': '导入工程', 'project.export': '导出工程',
  'point.read': '读取点值', 'point.edit': '编辑点表', 'channel.edit': '编辑通道', 'forwarding.read': '查看转发', 'forwarding.edit': '编辑转发', 'forward.mcp.manage': '管理 Codex 接入', 'screen.view': '查看画面', 'screen.edit': '编辑画面', 'rule.edit': '编辑规则',
  'equipment.template.read': '读取设备模板', 'equipment.template.edit': '编辑设备模板',
  'patrol.request': '发起单点巡视',
  'alarm.recovery.install': '安装告警恢复结果',
  'history.retention.manage': '管理历史保留策略', 'history.retention.execute': '执行历史清理',
  'alarm.read': '查询告警', 'alarm.export': '导出告警', 'alarm.ack': '确认告警', 'alarm.shelve': '告警搁置与检修抑制', 'event.read': '查询事件', 'event.export': '导出事件', 'history.read': '查询历史', 'history.export': '导出历史',
  'control.read': '查询控制目标与命令', 'control.edit': '编辑设备控制目标与场景', 'control.request': '申请设备与场景控制', 'control.approve': '审批控制', 'control.cancel': '取消控制', 'backup.full.export': '导出完整备份', 'backup.full.restore': '恢复完整备份',
  'secret.use': '使用机密引用', 'secret.import': '导入机密', 'secret.export': '导出机密', 'diagnostics.read': '读取诊断', 'logs.read': '读取日志', 'protocol.trace': '跟踪报文', 'network.test': '网络测试',
  'channel.restart': '重启通道', 'protocol.interrogate': '总召唤', 'protocol.timeSync': '时间同步', 'simulation.manage': '管理仿真', 'system.info.read': '查看系统信息', 'deployment.manage': '管理部署', 'database.configure': '配置数据库'
};

export const permissionLabel = key => permissionNames[key] || key;
const groups = [
  ['workspace', '工作区入口'], ['runtime', '运行监控'], ['engineering', '工程配置'],
  ['identity', '账号与授权'], ['maintenance', '维护与部署'], ['sensitive', '控制与机密']
];
function permissionGroup(key) {
  const prefix = key.split('.')[0];
  if (prefix === 'workspace') return 'workspace';
  if (['iam', 'identity', 'audit'].includes(prefix)) return 'identity';
  if (['control', 'secret'].includes(prefix)) return 'sensitive';
  if (['system', 'diagnostics', 'logs', 'protocol', 'network', 'simulation', 'deployment', 'database', 'backup'].includes(prefix) || key === 'channel.restart') return 'maintenance';
  if (['project', 'channel', 'forwarding', 'rule'].includes(prefix) || key.endsWith('.edit')) return 'engineering';
  return 'runtime';
}
export function groupedPermissions(keys, search = '') {
  const query = search.trim().toLocaleLowerCase();
  return groups.map(([id, name]) => ({id, name, permissions: keys.filter(key => permissionGroup(key) === id && (!query || `${name} ${permissionLabel(key)} ${key}`.toLocaleLowerCase().includes(query)))})).filter(group => group.permissions.length);
}

export const auditActions = {'protocol.event.observed':'协议阶段事件','protocol.event.problem':'协议异常事件','protocol.event.gap':'协议事件缺口','network.channel.observed':'通道状态采样','network.channel.problem':'通道异常采样','network.channel.unavailable':'通道观测不可用','network.channel.counter_reset':'通道计数重置','network.channel.window':'通道统计窗口','network.channel.window.warning':'通道异常统计窗口','network.observation.gap':'网络日志缺口','network.journal':'网络记录器生命周期','audit.retention.record':'日志已归档并清理原载荷','performance.http.window':'HTTP 性能窗口','performance.http.slow':'HTTP 慢请求','performance.journal':'性能记录器生命周期','identity.login.rejected':'登录请求被拒绝', 'task.queue.rejected':'任务未受理', 'audit.journal':'日志服务状态',
  'forward.connection.observed':'节点连接观测',
  'project.engineering.initialize':'初始化工程',
  'project.engineering.save':'保存工程资料',
  'project.engineering.generate':'生成工程配置',
  'equipment.scope.installed':'安装设备范围',
  'patrol.request':'申请单点巡视', 'patrol.dispatch':'发送巡视请求', 'patrol.result':'接收巡视结果', 'patrol.timeout':'巡视结果超时', 'patrol.stopped':'巡视等待中止',
    'control.target.save': '保存控制目标草稿', 'control.request': '申请设备控制', 'control.approve': '审批设备控制', 'control.cancel': '取消未发送控制', 'control.dispatch': '准备发送控制', 'control.result': '留存控制结果',
    'identity.bootstrap': '初始化管理员', 'identity.recovery': '恢复管理员资格', 'equipment.directory.save': '保存设备目录', 'alarm.ack': '确认告警', 'alarm.shelve': '设置或解除告警搁置/检修抑制', 'alarm.activated': '告警激活', 'alarm.recovered': '告警恢复', 'project.publication.create': '创建发布任务', 'project.publication.transition': '变更发布阶段', 'project.publication.applied': '确认发布生效', 'project.publication.recovery': '恢复发布任务', 'project.publication.reconcile': '核查发布状态', 'iam.capabilities.read': '读取管理能力', 'iam.user.list': '查询账号', 'iam.role.list': '查询角色', 'iam.binding.list': '查询角色范围', 'iam.system.list': '查询系统主体', 'iam.permission.list': '查询权限字典', 'audit.archive.read': '读取归档原文', 'audit.query': '查询审计', 'identity.login': '登录', 'identity.logout': '退出登录', 'identity.password.change': '自助修改密码',
    'iam.user.create': '创建账号', 'iam.user.update': '修改账号',
    'iam.role.create': '创建角色', 'iam.role.update': '修改角色',
    'iam.binding.create': '分配角色与范围', 'iam.binding.update': '修改角色与范围',
    'iam.system.create': '登记系统主体', 'iam.system.update': '修改系统主体',
    'audit.read': '查询审计', 'audit.export': '导出审计', 'audit.instance.read': '查询系统与安全日志', 'audit.instance.export': '导出系统与安全日志',
    'iam.user.reset_password': '重置临时口令', 'iam.session.revoke': '管理员退出会话', 'iam.session.list': '查询会话', 'iam.member.add': '加入工程', 'iam.member.remove': '移出工程', 'iam.member.lookup': '核对成员候选', 'iam.access.read': '核验角色与范围'
};
export function auditActionLabel(action) { return auditActions[action] || action; }
export const outcomeNames = Object.freeze({success: '成功', failed: '失败', denied: '拒绝', conflict: '冲突'});
