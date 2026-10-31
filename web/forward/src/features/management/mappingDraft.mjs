import {isEditableIec61850Channel, iec61850AddressDefaults, validateIec61850Address} from './iec61850Draft.mjs';

export const MAPPING_KINDS = {
  bindings: '点位绑定',
  mappings: '点值转换',
  mappingGroups: '映射组',
  forwardRules: '转发路由',
};

export const MAPPING_OPERATIONS = ['直接复制', '乘以比例', '加上偏移', '比例与偏移', '布尔取反'];
export const IEC104_INPUT_TYPES = [1, 2, 3, 4, 9, 10, 11, 12, 13, 14, 21, 30, 31, 34, 35, 36];
export const IEC104_OUTPUT_TYPES = [1, 13, 30, 36];
export const ROUTE_SEND_MODES = {
  onChange: '变化发送', everyUpdate: '每次更新发送', periodic: '周期发送', changeOrPeriodic: '变化或周期发送',
};
export const ROUTE_QUALITIES = {good: '正常', suspect: '可疑', bad: '无效'};

const clone = value => JSON.parse(JSON.stringify(value));
const items = (project, kind) => project?.[kind] ?? [];
const required = (condition, message) => { if (!condition) throw new Error(message); };
const enabled = record => record.enabled !== false;

export function parseMappingProject(text) {
  const project = JSON.parse(text);
  required(project && typeof project === 'object' && !Array.isArray(project), '工程必须是 JSON 对象。');
  required(project.schemaVersion === 6, '专用映射编辑器仅支持 schemaVersion 6。');
  for (const kind of ['points', 'channels', ...Object.keys(MAPPING_KINDS)]) {
    required(project[kind] === undefined || Array.isArray(project[kind]), `${kind} 必须是数组，请先修正工程 JSON。`);
  }
  return project;
}

export function isIec104Channel(channel) {
  return channel?.protocol === 0 && ['iec104-client', 'iec104-server'].includes(channel.config?.type);
}

export function channelAcceptsBinding(channel, mode) {
  return (isIec104Channel(channel) || isEditableIec61850Channel(channel)) && channel.role === mode;
}

export function isEditableBinding(binding, project) {
  const channel = items(project, 'channels').find(channel => channel?.id === binding?.channelId);
  return (binding?.address?.type === 'iec104' && isIec104Channel(channel))
    || (binding?.address?.type === 'iec61850' && isEditableIec61850Channel(channel));
}

export function changeBindingProtocol(draft, type) {
  required(draft?.kind === 'bindings' && draft.mode === 'create', '已有绑定的地址协议不可在表单中转换。');
  required(['iec104', 'iec61850'].includes(type), '请选择支持的绑定协议。');
  return {...draft, record: {...draft.record, channelId: '', address: type === 'iec104'
    ? {type, ioa: 0, typeId: 1} : iec61850AddressDefaults(draft.record.mode)}};
}

export function beginMappingDraft({text, revision, kind, id, bindingMode = 0}) {
  required(Object.hasOwn(MAPPING_KINDS, kind), '不支持的映射集合。');
  const project = parseMappingProject(text);
  const defaults = {
    bindings: {id: '', pointId: '', channelId: '', mode: bindingMode, address: {type: 'iec104', ioa: 0, typeId: 1}, enabled: true},
    mappings: {id: '', sourcePointId: '', targetPointId: '', operation: 0, scale: 1, offset: 0, enabled: true, groupId: ''},
    mappingGroups: {id: '', name: '', enabled: true},
    forwardRules: {id: '', sourceChannelId: '', targetChannelId: '', mappingGroupId: '', enabled: true},
  };
  let record = defaults[kind];
  if (id !== undefined) {
    const matches = items(project, kind).filter(item => item?.id === id);
    required(matches.length === 1, '记录不存在或 ID 重复，请先修正工程 JSON。');
    if (kind === 'bindings') required(isEditableBinding(matches[0], project), '非 IEC104 / IEC61850 绑定请使用工程 JSON 编辑，专用表单不会改写其地址。');
    record = {...record, ...clone(matches[0])};
    if (kind === 'bindings' && record.address?.type === 'iec61850') record.address = {...iec61850AddressDefaults(record.mode), ...record.address};
  }
  return {kind, mode: id === undefined ? 'create' : 'edit', originalId: id, record, baselineText: text, baselineRevision: revision};
}

export function mappingDraftConflict(draft, text, revision) {
  return draft && (draft.baselineText !== text || draft.baselineRevision !== revision)
    ? '工程文本或草稿修订已变化。请取消本次表单，再读取最新内容，避免覆盖其他修改。' : '';
}

function reference(project, kind, id, label) {
  required(typeof id === 'string' && id.trim().length > 0, `请选择${label}稳定 ID。`);
  const matches = items(project, kind).filter(item => item?.id === id);
  required(matches.length === 1, `${label}不存在或 ID 重复。`);
  return matches[0];
}

const object = value => value !== null && typeof value === 'object' && !Array.isArray(value);

export function routeStrategyValues(record) {
  const filter = object(record?.filter) ? record.filter : {};
  const policy = object(record?.sendPolicy) ? record.sendPolicy : {};
  return {
    filter: {pointIds: [], qualities: Object.keys(ROUTE_QUALITIES), ...filter},
    sendPolicy: {mode: 'onChange', deadband: 0, intervalMs: 1000, durable: false, ...policy},
  };
}

export function patchRouteStrategy(draft, section, field, value) {
  required(draft?.kind === 'forwardRules' && ['filter', 'sendPolicy'].includes(section), '请先选择转发路由表单。');
  const strategy = {...(object(draft.record[section]) ? draft.record[section] : {})};
  if (value === undefined) delete strategy[field];
  else strategy[field] = value;
  return {...draft, record: {...draft.record, [section]: strategy}};
}

export function routeStrategySummary(record) {
  const {filter, sendPolicy} = routeStrategyValues(record);
  const points = Array.isArray(filter.pointIds) ? (filter.pointIds.length ? `${filter.pointIds.length} 个输出点` : '全部输出点') : '点位过滤无效';
  const qualities = Array.isArray(filter.qualities) ? filter.qualities.map(value => ROUTE_QUALITIES[value] ?? String(value)).join(' / ') : '品质过滤无效';
  const range = filter.minimum !== undefined || filter.maximum !== undefined ? ` · 范围 ${filter.minimum ?? '不限'}～${filter.maximum ?? '不限'}` : '';
  const interval = ['periodic', 'changeOrPeriodic'].includes(sendPolicy.mode) ? ` · ${String(sendPolicy.intervalMs)} ms` : '';
  const deadband = sendPolicy.deadband ? ` · 死区 ${String(sendPolicy.deadband)}` : '';
  return `${points} · ${qualities || '未选择品质'}${range} · ${ROUTE_SEND_MODES[sendPolicy.mode] ?? '发送模式无效'}${interval}${deadband}${sendPolicy.durable === true ? ' · 持久补发' : ''}`;
}

function validateRouteStrategy(project, record) {
  if (record.filter !== undefined) {
    required(object(record.filter), '路由 filter 必须是对象。');
    const {pointIds = [], qualities = Object.keys(ROUTE_QUALITIES), minimum, maximum} = record.filter;
    required(Array.isArray(pointIds), '过滤点位须为稳定 ID 数组。');
    required(new Set(pointIds).size === pointIds.length, '过滤点位稳定 ID 不能重复。');
    for (const id of pointIds) reference(project, 'points', id, '过滤点位');
    required(Array.isArray(qualities) && qualities.length > 0 && qualities.every(value => Object.hasOwn(ROUTE_QUALITIES, value)) && new Set(qualities).size === qualities.length, '请选择至少一种品质，且品质不能重复。');
    required(minimum === undefined || Number.isFinite(minimum), '数值过滤下限须为有限数或留空。');
    required(maximum === undefined || Number.isFinite(maximum), '数值过滤上限须为有限数或留空。');
    required(minimum === undefined || maximum === undefined || minimum <= maximum, '数值过滤下限不能大于上限。');
  }
  if (record.sendPolicy !== undefined) {
    required(object(record.sendPolicy), '路由 sendPolicy 必须是对象。');
    const {mode = 'onChange', deadband = 0, intervalMs = 1000, durable = false} = record.sendPolicy;
    required(typeof mode === 'string' && Object.hasOwn(ROUTE_SEND_MODES, mode), '请选择支持的路由发送模式。');
    required(Number.isFinite(deadband) && deadband >= 0, '发送死区须为有限非负数。');
    required(Number.isInteger(intervalMs) && intervalMs >= 100 && intervalMs <= 86400000, '发送周期须为 100～86400000 毫秒的整数。');
    required(typeof durable === 'boolean', '持久补发状态须为布尔值。');
  }
}

function validateRecord(project, kind, record) {
  required(typeof record.id === 'string' && record.id.trim().length > 0, '请输入稳定 ID。');
  required(typeof record.enabled === 'boolean', '启用状态必须是布尔值。');
  if (kind === 'mappingGroups') {
    required(typeof record.name === 'string' && record.name.trim().length > 0, '请输入映射组名称。');
  } else if (kind === 'bindings') {
    const point = reference(project, 'points', record.pointId, '点位');
    const channel = reference(project, 'channels', record.channelId, '通道');
    required(enabled(channel), '绑定不能引用禁用通道，包括禁用的绑定。');
    required(record.mode === 0 || record.mode === 1, '请选择输入或输出方向。');
    required(channelAcceptsBinding(channel, record.mode), '输入绑定须选择采集 Client，输出绑定须选择转发 Server。');
    if (record.address?.type === 'iec61850') {
      required(isEditableIec61850Channel(channel), 'IEC61850 地址须引用对应 MMS 通道。');
      validateIec61850Address(record.address, record.mode, {enabled: enabled(record)});
      return;
    }
    required(record.address?.type === 'iec104' && isIec104Channel(channel), 'IEC104 地址须引用对应 IEC104 通道。');
    required(Number.isInteger(record.address.ioa) && record.address.ioa >= 0 && record.address.ioa <= 16777215, 'IOA 须为 0～16777215 的整数。');
    const types = record.mode === 0 ? IEC104_INPUT_TYPES : IEC104_OUTPUT_TYPES;
    required(types.includes(record.address.typeId), '请选择该方向支持的 IEC104 类型标识。');
    if (enabled(record)) {
      const typeId = record.address.typeId;
      const status = [1, 2, 3, 4, 30, 31].includes(typeId);
      const valueType = [1, 2, 30].includes(typeId) ? 0 : [3, 4, 11, 12, 31, 35].includes(typeId) ? 1 : 2;
      required(point.kind === (status ? 0 : 1) && point.valueType === valueType, '类型标识与点位的种类或值类型不匹配。');
      if ([30, 31, 34, 35, 36].includes(typeId)) required(typeof channel.config.stationTimeZone === 'string' && channel.config.stationTimeZone.trim(), 'CP56 时标输入或输出需要通道 stationTimeZone，请先配置通道时区。');
    }
  } else if (kind === 'mappings') {
    required(Number.isInteger(record.operation) && record.operation >= 0 && record.operation <= 4, '请选择支持的转换操作。');
    required(Number.isFinite(record.scale) && Number.isFinite(record.offset), '比例与偏移须为有限数。');
    if ([0, 4].includes(record.operation)) required(record.scale === 1 && record.offset === 0, '直接复制和布尔取反必须使用比例 1、偏移 0。');
    if (enabled(record)) {
      const source = reference(project, 'points', record.sourcePointId, '源点位');
      const target = reference(project, 'points', record.targetPointId, '目标点位');
      const group = reference(project, 'mappingGroups', record.groupId, '映射组');
      required(enabled(group), '启用转换须引用启用映射组。');
      required(source.id !== target.id, '转换不能写回同一个点；原值直转只需空映射组与路由。');
      if (record.operation === 4) required(source.kind === 0 && target.kind === 0 && source.valueType === 0 && target.valueType === 0, '布尔取反须使用两个 Boolean 状态点。');
      else if (record.operation === 0) required(source.kind === target.kind && (source.valueType === 0) === (target.valueType === 0), '直接复制须同种类且同为布尔值或数值。');
      else required(source.kind === 1 && target.kind === 1 && source.valueType !== 0 && target.valueType !== 0, '比例和偏移转换须使用数值测量点。');
      required(!items(project, 'bindings').some(binding => binding?.enabled !== false && binding?.mode === 0 && binding?.pointId === target.id), '目标点已有输入绑定，请选择派生点，避免两个运行写入源。');
    }
  } else if (kind === 'forwardRules') {
    validateRouteStrategy(project, record);
    if (enabled(record)) {
      const source = reference(project, 'channels', record.sourceChannelId, '源通道');
      const target = reference(project, 'channels', record.targetChannelId, '目标通道');
      const group = reference(project, 'mappingGroups', record.mappingGroupId, '映射组');
      required(enabled(source) && enabled(target) && enabled(group), '启用路由须引用启用的通道和映射组。');
      required(source.id !== target.id, '源通道和目标通道不能相同。');
    }
  }
}

export function mappingDeletionImpact(project, kind, id) {
  reference(project, kind, id, '记录');
  const cascades = kind === 'mappingGroups' ? {
    mappings: items(project, 'mappings').filter(item => item?.groupId === id).map(item => item.id),
    forwardRules: items(project, 'forwardRules').filter(item => item?.mappingGroupId === id).map(item => item.id),
  } : {};
  let affectedRoutes = [];
  if (kind === 'mappings') {
    const mapping = items(project, kind).find(item => item?.id === id);
    affectedRoutes = items(project, 'forwardRules').filter(item => item?.mappingGroupId === mapping.groupId).map(item => item.id);
  }
  if (kind === 'bindings') {
    const binding = items(project, kind).find(item => item?.id === id);
    affectedRoutes = items(project, 'forwardRules').filter(item => item?.sourceChannelId === binding.channelId || item?.targetChannelId === binding.channelId).map(item => item.id);
  }
  return {cascades, affectedRoutes};
}

export function beginMappingDeletion({text, revision, kind, id}) {
  required(Object.hasOwn(MAPPING_KINDS, kind), '不支持的映射集合。');
  const project = parseMappingProject(text);
  const record = reference(project, kind, id, '记录');
  return {kind, mode: 'delete', originalId: id, record: clone(record), baselineText: text, baselineRevision: revision,
    impact: mappingDeletionImpact(project, kind, id), confirmed: false};
}

export function writeMappingDraft({text, revision, draft}) {
  required(draft && Object.hasOwn(MAPPING_KINDS, draft.kind), '未选择有效的映射编辑表单。');
  required(!mappingDraftConflict(draft, text, revision), mappingDraftConflict(draft, text, revision));
  const project = parseMappingProject(text);
  const {kind, mode, originalId} = draft;
  let record = draft.record;
  const collection = items(project, kind);
  if (mode === 'delete') {
    required(draft.confirmed === true, '请先核对并确认删除影响。');
    const impact = mappingDeletionImpact(project, kind, originalId);
    const next = {...project, [kind]: collection.filter(item => item?.id !== originalId)};
    for (const dependentKind of Object.keys(impact.cascades)) {
      const groupField = dependentKind === 'mappings' ? 'groupId' : 'mappingGroupId';
      next[dependentKind] = items(project, dependentKind).filter(item => item?.[groupField] !== originalId);
    }
    return JSON.stringify(next, null, 2);
  }
  if (kind === 'forwardRules' && draft.routePointIdsText !== undefined) {
    required(typeof draft.routePointIdsText === 'string', '过滤点位输入须为文本。');
    record = {...record, filter: {...(object(record.filter) ? record.filter : {}), pointIds: draft.routePointIdsText.split(/\r?\n/).filter(value => value !== '')}};
  }
  required(mode === 'create' || mode === 'edit', '不支持的编辑操作。');
  if (mode === 'edit') {
    required(record.id === originalId, '已有记录的稳定 ID 不可修改。');
    const original = reference(project, kind, originalId, '记录');
    if (kind === 'bindings') {
      required(isEditableBinding(original, project), '非 IEC104 / IEC61850 绑定请使用工程 JSON 编辑。');
      required(record.address?.type === original.address.type, '已有绑定的地址协议不可在表单中转换。');
    }
  } else required(!collection.some(item => item?.id === record.id), '该集合已有相同 ID。');
  validateRecord(project, kind, record);
  // Merge edited fields into the original record so imported extension fields survive.
  const nextRecord = mode === 'edit' ? {...collection.find(item => item?.id === originalId), ...clone(record)} : clone(record);
  if (kind === 'bindings' && mode === 'edit') nextRecord.address = {...collection.find(item => item?.id === originalId).address, ...clone(record.address)};
  const next = {...project, [kind]: mode === 'edit' ? collection.map(item => item?.id === originalId ? nextRecord : item) : [...collection, nextRecord]};
  return JSON.stringify(next, null, 2);
}

export function pageMappingRecords(project, kind, query, offset = 0, limit = 25, bindingMode) {
  const needle = query.trim().toLocaleLowerCase();
  const fields = ['id', 'name', 'pointId', 'channelId', 'sourcePointId', 'targetPointId', 'groupId', 'sourceChannelId', 'targetChannelId', 'mappingGroupId'];
  const matches = items(project, kind).filter(item => item && typeof item === 'object' && (kind !== 'bindings' || bindingMode === undefined || item.mode === bindingMode) && (!needle || fields.some(field => String(item[field] ?? '').toLocaleLowerCase().includes(needle))));
  const safeLimit = Math.min(50, Math.max(1, Number.isInteger(limit) ? limit : 25));
  const safeOffset = Math.max(0, Math.min(Number.isInteger(offset) ? offset : 0, Math.max(0, Math.ceil(matches.length / safeLimit) - 1) * safeLimit));
  return {rows: matches.slice(safeOffset, safeOffset + safeLimit), total: matches.length, offset: safeOffset, limit: safeLimit};
}

export function mappingReferenceSuggestions(project, kind, query, predicate = () => true) {
  const needle = query.trim().toLocaleLowerCase();
  const matches = items(project, kind).filter(item => item && typeof item.id === 'string' && predicate(item) &&
    (!needle || `${item.id} ${item.name ?? ''}`.toLocaleLowerCase().includes(needle)));
  return {rows: matches.slice(0, 20), total: matches.length};
}
