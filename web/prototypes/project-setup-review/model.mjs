// Review-only browser data. This is not a SCADA project or package contract.
export const STORAGE_KEY = 'powercomm.project-setup-review.v1';
export const SCHEMES = Object.freeze({
  forward: {name: '转发', subtitle: '采集与协议转发', icon: 'forward', description: '通信连接、点表和转发映射。', example: '北山站转发工程'},
  auxiliary: {name: '辅控', subtitle: '站区辅助设备监视', icon: 'devices', description: '环境、消防、安防等辅助设备监视。', example: '北山站辅控工程'},
  central: {name: '集控', subtitle: '电力设备集中监视', icon: 'points', description: '电气设备、接线画面和多站总览。', example: '区域集控工程'},
});
export function parseProject(raw) {
  if (raw === null) return null;
  const value = JSON.parse(raw);
  if (!value || value.reviewSchemaVersion !== 1 || typeof value.projectId !== 'string'
      || !/^[a-zA-Z0-9-]{1,64}$/.test(value.projectId)
      || typeof value.name !== 'string' || !value.name.trim() || value.name.trim() !== value.name
      || value.name.length > 64 || /[\u0000-\u001f\u007f]/u.test(value.name)
      || !Object.hasOwn(SCHEMES, value.scheme)
      || !['draft', 'running', 'stopped', 'pendingActivation'].includes(value.status)
      || typeof value.createdAt !== 'string' || !Number.isFinite(Date.parse(value.createdAt)))
    throw new Error('Invalid review project');
  return value;
}
export function validateName(value) {
  const name = value.trim();
  if (!name) return {error: '请填写工程名称。'};
  if (name.length > 64 || /[\u0000-\u001f\u007f]/u.test(name)) return {error: '工程名称需为 1～64 个字符，且不能包含控制字符。'};
  return {name};
}
export function projectStatus(status) {
  return {draft: '待配置', running: '运行中', stopped: '已停用', pendingActivation: '待启用'}[status];
}
