// Declarative display semantics only; never commands or executable conditions.
export const twoTerminalSwitches = Object.freeze(['breaker', 'disconnector', 'loadSwitch',
  'drawiconSwitch', 'drawiconDisconnector', 'drawiconTruckSwitch']);
export const stateMeanings = Object.freeze(['open', 'closed', 'intermediate', 'invalid', 'earthed',
  'rackedIn', 'rackedOut', 'test', 'active', 'inactive']);
export const meaningLabels = Object.freeze({open: '断开', closed: '闭合', intermediate: '中间位',
  invalid: '矛盾／异常位', earthed: '接地', rackedIn: '工作位置', rackedOut: '移出位置',
  test: '试验位置', active: '置位', inactive: '未置位'});
export const statusRoles = Object.freeze([
  {key: 'racking', label: '手车位置'}, {key: 'earthing', label: '接地状态'},
  {key: 'trip', label: '跳闸标志'}, {key: 'storedEnergy', label: '储能状态'},
  {key: 'local', label: '就地／远方'}, {key: 'blocked', label: '闭锁状态'},
  {key: 'maintenance', label: '检修状态'}, {key: 'alarm', label: '告警标志'},
].map(Object.freeze));
export const statusRoleKeys = Object.freeze(statusRoles.map(role => role.key));
