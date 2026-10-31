const roles = Object.freeze({client: 0, server: 1, sender: 2, receiver: 3});
const origins = new Set(['acquisition', 'forwarding', 'status']);

export function runtimeChannelReference(channel, from) {
  if (!origins.has(from) || !channel || typeof channel.id !== 'string' || !channel.id.trim()
      || !Object.hasOwn(roles, channel.role)) return null;
  return {from, id: channel.id, role: roles[channel.role],
    section: ['server', 'sender'].includes(channel.role) ? 'forwarding' : 'acquisition'};
}

// The applied channel is only a locator. Never copy its runtime configuration into a draft.
export function resolveDraftChannel(text, reference) {
  if (!reference?.id) return {status: 'none', message: ''};
  let project;
  try {project = JSON.parse(text);} catch {return {status: 'unavailable', message: '尚未取得可核验的完整草稿，暂不能定位通道。'};}
  if (project?.schemaVersion !== 6 || !Array.isArray(project.channels))
    return {status: 'unavailable', message: '当前草稿格式无法核验，请查看高级配置。'};
  const matches = project.channels.filter(channel => channel?.id === reference.id);
  if (!matches.length) return {status: 'missing', message: '当前草稿已无此运行通道；可能尚未导入或已从草稿删除。不会自动新建或复制运行配置。'};
  if (matches.length !== 1) return {status: 'ambiguous', message: '草稿中有重复通道 ID，不能唯一定位。请先核对高级配置。'};
  if (matches[0].role !== reference.role) return {status: 'changed', message: '草稿通道的采集/转发角色已改变，请在配置目录中核对，未自动打开编辑表单。'};
  return {status: 'ready', channel: matches[0], message: '已按稳定 ID 定位草稿通道。运行值和草稿配置可能不同，修改后仍需保存、校验与应用。'};
}
