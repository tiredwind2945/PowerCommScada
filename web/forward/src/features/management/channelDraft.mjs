import {defaultClientSettings, validateClient} from '@powercomm/channel-ui/model';
import {isEditableIec61850Channel, iec61850ConfigDefaults, validateIec61850Config, subscriptionDefaults} from './iec61850Draft.mjs';

export const NEW_CHANNEL_TYPES = ['iec104-client', 'iec104-server', 'iec61850-client', 'iec61850-server'];
const clone = value => JSON.parse(JSON.stringify(value));
const items = (project, key) => project?.[key] ?? [];
const required = (condition, message) => { if (!condition) throw new Error(message); };
const object = value => value && typeof value === 'object' && !Array.isArray(value);
const unique = values => [...new Set(values.filter(value => typeof value === 'string' && value))];

export function parseChannelProject(text) {
  const project = JSON.parse(text);
  required(object(project), '工程必须是 JSON 对象。');
  required(project.schemaVersion === 6, '通道编辑器仅支持 schemaVersion 6。');
  for (const key of ['channels', 'points', 'bindings', 'forwardRules', 'mappings', 'mappingGroups'])
    required(project[key] === undefined || Array.isArray(project[key]), `${key} 必须是数组，请先修正工程 JSON。`);
  return project;
}

function channelReference(project, id) {
  const matches = items(project, 'channels').filter(channel => channel?.id === id);
  required(matches.length === 1 && typeof id === 'string' && id.trim(), '通道不存在或 ID 重复，请先修正工程 JSON。');
  return matches[0];
}

export function isEditableIec104Channel(channel) {
  return channel?.protocol === 0 && (
    (channel.role === 0 && channel.config?.type === 'iec104-client') ||
    (channel.role === 1 && channel.config?.type === 'iec104-server'));
}

function configDefaults(type) {
  if (type.startsWith('iec61850-')) return iec61850ConfigDefaults(type);
  return type === 'iec104-client' ? {type, ...defaultClientSettings()} : {
    type: 'iec104-server', listenAddress: '0.0.0.0', port: 2404, commonAddress: 1,
    maximumConnections: 4, independentSessions: false, interrogationEnabled: true,
    clockSynchronizationEnabled: true,
    stationTimeZone: 'UTC',
  };
}

export const isEditableChannel = channel => isEditableIec104Channel(channel) || isEditableIec61850Channel(channel);

export function beginChannelDraft({text, revision, mode = 'create', id, type = 'iec104-client'}) {
  required(['create', 'copy', 'edit'].includes(mode), '不支持的通道编辑操作。');
  const project = parseChannelProject(text);
  let record;
  if (mode === 'create') {
    required(NEW_CHANNEL_TYPES.includes(type), '新增专用表单仅支持 IEC104 或 IEC61850 MMS Client/Server。');
    record = {id: '', name: '', enabled: true, protocol: type.startsWith('iec61850-') ? 1 : 0, role: type.endsWith('-client') ? 0 : 1,
      config: configDefaults(type)};
  } else {
    record = clone(channelReference(project, id));
    if (record.enabled === undefined) record.enabled = true;
    if (isEditableChannel(record)) record.config = {...configDefaults(record.config.type), ...record.config};
    if (isEditableIec61850Channel(record) && record.role === 0 && Array.isArray(record.config.subscriptions))
      record.config.subscriptions = record.config.subscriptions.map(item => item && typeof item === 'object' && !Array.isArray(item) ? {...subscriptionDefaults(), ...item} : item);
    if (isEditableIec61850Channel(record) && record.role === 1 && Array.isArray(record.config.networkBindings))
      record.config.networkBindings = record.config.networkBindings.map(item => item && typeof item === 'object' && !Array.isArray(item) ? {networkLeg: '', ...item} : item);
    if (mode === 'copy') record = {...record, id: '', name: `${record.name || id}（副本）`, enabled: false};
  }
  return {mode, originalId: mode === 'create' ? undefined : id, record,
    baselineText: text, baselineRevision: revision};
}

export function channelDraftConflict(draft, text, revision) {
  return draft && (draft.baselineText !== text || draft.baselineRevision !== revision)
    ? '工程文本或草稿修订已变化。请取消本次通道表单，再读取最新内容，避免覆盖其他修改。' : '';
}

export function channelReferenceImpact(project, id) {
  channelReference(project, id);
  const bindings = items(project, 'bindings').filter(binding => binding?.channelId === id);
  const routes = items(project, 'forwardRules').filter(route => route?.sourceChannelId === id || route?.targetChannelId === id);
  const groupIds = new Set(routes.map(route => route?.mappingGroupId).filter(value => typeof value === 'string'));
  const mappings = items(project, 'mappings').filter(mapping => mapping && groupIds.has(mapping.groupId));
  return {bindings: clone(bindings), routes: clone(routes),
    pointIds: unique([...bindings.map(binding => binding.pointId), ...mappings.flatMap(mapping => [mapping.sourcePointId, mapping.targetPointId])]),
    mappingIds: unique(mappings.map(mapping => mapping.id)), mappingGroupIds: unique(routes.map(route => route.mappingGroupId))};
}

export function beginChannelDeletion({text, revision, id}) {
  const project = parseChannelProject(text);
  return {mode: 'delete', originalId: id, record: clone(channelReference(project, id)),
    baselineText: text, baselineRevision: revision, confirmed: false, impact: channelReferenceImpact(project, id)};
}

function validateChannel(record) {
  required(object(record), '未填写有效的通道字段。');
  required(typeof record.id === 'string' && record.id.trim(), '请输入稳定 ID。');
  required(typeof record.name === 'string' && record.name.trim(), '请输入通道名称。');
  required(typeof record.enabled === 'boolean', '启用状态必须是布尔值。');
  if (isEditableIec61850Channel(record)) {validateIec61850Config(record.config); return;}
  if (!isEditableIec104Channel(record)) return;
  const server = record.config.type === 'iec104-server';
  // The shared helper caps reconnect at one hour; ProjectModel accepts any positive signed int.
  const failure = validateClient(server ? record.config : {...record.config, reconnectIntervalMs: 1}, 65535, server);
  required(!failure, failure);
  if (server) {
    required(typeof record.config.stationTimeZone === 'string' && record.config.stationTimeZone.trim(), '转发站点时区不能为空；带时标输出按此时区编码。');
    required(Number.isInteger(record.config.maximumConnections) && record.config.maximumConnections >= 1 && record.config.maximumConnections <= 10,
      '最大连接数须为 1～10 的整数。');
    for (const key of ['independentSessions', 'interrogationEnabled', 'clockSynchronizationEnabled'])
      required(typeof record.config[key] === 'boolean', `${key} 必须是布尔值。`);
  } else {
    required(Number.isInteger(record.config.reconnectIntervalMs) && record.config.reconnectIntervalMs >= 1 && record.config.reconnectIntervalMs <= 2147483647,
      '重连间隔须为 1～2147483647 毫秒的整数。');
    for (const key of ['localAddress', 'stationTimeZone']) required(typeof record.config[key] === 'string', `${key} 必须是字符串。`);
    for (const key of ['autoReconnect', 'automaticGeneralInterrogation']) required(typeof record.config[key] === 'boolean', `${key} 必须是布尔值。`);
  }
}

export function writeChannelDraft({text, revision, draft}) {
  required(draft && ['create', 'copy', 'edit', 'delete'].includes(draft.mode), '未选择有效的通道编辑表单。');
  const conflict = channelDraftConflict(draft, text, revision);
  required(!conflict, conflict);
  const project = parseChannelProject(text);
  const channels = items(project, 'channels');
  if (draft.mode === 'delete') {
    const original = channelReference(project, draft.originalId);
    required(draft.confirmed === true, '请先核对并确认通道及关联绑定、路由的删除范围。');
    // Match actual foreign keys: duplicate child IDs in an invalid draft must not remove unrelated rows.
    const next = {...project, channels: channels.filter(channel => channel?.id !== original.id)};
    for (const [key, references] of [['bindings', ['channelId']], ['forwardRules', ['sourceChannelId', 'targetChannelId']]])
      if (project[key] !== undefined) next[key] = project[key].filter(record => !references.some(field => record?.[field] === original.id));
    return JSON.stringify(next, null, 2);
  }
  const {record, mode} = draft;
  required(object(record), '未填写有效的通道字段。');
  let nextRecord = clone(record);
  if (mode !== 'create') {
    const original = channelReference(project, draft.originalId);
    required(record.protocol === original.protocol && record.role === original.role && record.config?.type === original.config?.type,
      '已有通道的协议、角色和配置类型不可通过此表单修改，请使用工程 JSON。');
    if (mode === 'edit') required(record.id === original.id, '已有通道的稳定 ID 不可修改。');
    if (!isEditableChannel(original)) required(JSON.stringify(record.config) === JSON.stringify(original.config), '其他协议的通信配置请使用工程 JSON 编辑。');
    nextRecord = {...clone(original), id: record.id, name: record.name, enabled: record.enabled,
      ...(isEditableChannel(original) ? {config: {...clone(original.config), ...clone(record.config)}} : {})};
  } else required(isEditableChannel(record), '新增专用表单仅支持 IEC104 或 IEC61850 MMS Client/Server。');
  validateChannel(nextRecord);
  if (mode !== 'edit') required(!channels.some(channel => channel?.id === nextRecord.id), '已有相同通道 ID，请填写新的稳定 ID。');
  const next = {...project, channels: mode === 'edit' ? channels.map(channel => channel?.id === draft.originalId ? nextRecord : channel) : [...channels, nextRecord]};
  return JSON.stringify(next, null, 2);
}

export const channelInScope = (channel, scope = 'all') => scope === 'forwarding' ? [1, 2].includes(channel?.role) : scope === 'acquisition' ? ![1, 2].includes(channel?.role) : true;

export function pageChannelRecords(project, query = '', offset = 0, limit = 25, scope = 'all') {
  const needle = query.trim().toLocaleLowerCase();
  const matches = items(project, 'channels').filter(channel => channel && typeof channel.id === 'string' && channelInScope(channel, scope) &&
    (!needle || `${channel.id} ${channel.name ?? ''} ${channel.config?.type ?? ''}`.toLocaleLowerCase().includes(needle)));
  const size = Number.isInteger(limit) ? Math.min(50, Math.max(1, limit)) : 25;
  const start = Number.isInteger(offset) && offset >= 0 && offset < matches.length ? offset : 0;
  return {rows: matches.slice(start, start + size), total: matches.length, offset: start, limit: size};
}
