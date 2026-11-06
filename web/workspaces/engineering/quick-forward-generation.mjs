import {createForwardingClient} from '../../features/forwarding/client.mjs';
import {createDestination, createMapping, mappingCanRun, sourceEligibility, newStableId, validateConfiguration, literalIp} from '../../features/forwarding/model.mjs';
import {readPendingForwardingOperation, persistPendingForwardingOperation, clearPendingForwardingOperation} from '../../features/forwarding/pending.mjs';

// Fail before generating the collection draft; automatic forwarding supports
// only these semantics and must never silently omit the remaining rows.
export function unsupportedQuickCandidates(candidates) {
  if (!Array.isArray(candidates)) throw Error('未取得完整的点表检查结果，请重新检查。');
  return candidates.filter(candidate => !candidate || !['single_point', 'analog'].includes(candidate.type));
}

// The quick card editor only owns simple UDP/IEC104 targets. Anything else
// stays in the detailed forwarding editor and is never silently rewritten.
export function quickForwardingDestinations(configuration) {
  if (!configuration) return [];
  const destinations = configuration.destinations || [];
  const mappings = configuration.mappings || [];
  if (!destinations.length && !mappings.length) return [];
  if ((configuration.iec104Ranges || []).length)
    throw Error('现有工程包含 IEC 104 区间，请使用“高级配置与核查”中的转发配置核对；快捷卡片未覆盖。');
  if (destinations.length > 100)
    throw Error('现有工程包含超过 100 个转发目标，请使用“高级配置与核查”中的转发配置核对。');
  const byId = new Map();
  for (const destination of destinations) {
    if (!destination || !['udpSender', 'iec104Server'].includes(destination.protocol))
      throw Error('现有工程包含其他转发协议，请使用“高级配置与核查”中的转发配置核对；快捷卡片未覆盖。');
    if (destination.protocol === 'udpSender' && destination.udpSender?.payloadProfileId !== 'ev8000.point.v1')
      throw Error('现有 UDP 转发不是巡视点值格式，请使用“高级配置与核查”中的转发配置核对；快捷卡片未覆盖。');
    if (!destination.enabled)
      throw Error('现有转发目标已停用，请使用“高级配置与核查”中的转发配置核对；快捷卡片未覆盖。');
    byId.set(destination.destinationId, destination);
  }
  for (const mapping of mappings) {
    const destination = byId.get(mapping.destinationId);
    if (!destination || !mapping.enabled || mapping.operation !== 'direct' || mapping.scale !== 1 || mapping.offset !== 0
      || mapping.sourceKind === 'calculated'
      || destination.protocol === 'iec104Server' && !mappingCanRun(mapping, destination))
      throw Error('现有工程包含停用或自定义转发规则，请使用“高级配置与核查”中的转发配置核对；快捷卡片未覆盖。');
  }
  return destinations;
}

export function quickForwardingDestination(configuration) {
  const destinations = quickForwardingDestinations(configuration);
  if (destinations.length !== 1)
    throw Error('现有工程包含多个转发目标，请使用“高级配置与核查”中的转发配置核对；快捷卡片未覆盖。');
  return destinations[0];
}

// The read is version-bound to the draft; the write uses both returned CAS versions.
export async function prepareQuickForwarding(context, makeClient = createForwardingClient, {updateExisting = false} = {}) {
  if (readPendingForwardingOperation(context))
    throw Error('上次转发保存结果尚未核实，请在“高级配置与核查”中展开“高级转发映射与操作核查”，查询原操作。');
  const client = makeClient(context), draft = await client.draft();
  const hasExisting = draft.configuration.destinations.length || draft.configuration.mappings.length;
  if (hasExisting && !updateExisting) return {status: 'existing'};
  if (hasExisting) quickForwardingDestinations(draft.configuration);
  let cursor = '', points = [], nodeId = '';
  do {
    const page = await client.sources({afterPointId: cursor, limit: 128});
    if (page.revisionRowVersion !== draft.revisionRowVersion)
      throw Error('采集草稿已变化，请重新读取后生成转发草稿。');
    for (const point of page.points) {
      const eligible = sourceEligibility(point);
      if (!eligible.eligible || point.sourceKind === 'calculated' || !['single_point', 'analog'].includes(point.type))
        throw Error(`源点 ${point.name} 不支持此快捷转发，请在“高级配置与核查”中核对。`);
      if (nodeId && nodeId !== eligible.nodeId)
        throw Error('采集点属于多个节点，请分别配置转发目标。');
      nodeId = eligible.nodeId;
      points.push(point);
      if (points.length > 2048) throw Error('快捷转发最多支持 2048 个点，请分开配置。');
    }
    cursor = page.nextAfterPointId;
  } while (cursor);
  if (!points.length) throw Error('没有可转发的采集点，请先生成采集草稿。');
  if (hasExisting && draft.configuration.destinations.some(destination => destination.nodeId !== nodeId))
    throw Error('已有转发目标与采集节点不一致，请在“高级配置与核查”中核对。');
  return {status: 'ready', points, nodeId, existing: hasExisting ? draft.configuration : null,
    revisionRowVersion: draft.revisionRowVersion, configurationRowVersion: draft.configurationRowVersion};
}

function protocolOf(settings) {
  return settings.protocol === 'simulation' ? 'udpSender' : settings.protocol || 'udpSender';
}

function normalizedSettings(settings, existing) {
  const list = Array.isArray(settings) ? settings : [settings];
  if (!list.length) throw Error('至少配置一个转发目标。');
  if (list.length > 100) throw Error('转发目标最多 100 个。');
  const destinations = existing?.destinations || [];
  return list.map(setting => {
    if (!setting || typeof setting !== 'object') throw Error('转发目标参数无效。');
    if (setting.newCard) return setting;
    if (setting.destinationId) {
      if (!destinations.some(destination => destination.destinationId === setting.destinationId))
        throw Error('转发目标已变化，请重新读取后再保存。');
      return setting;
    }
    // A single caller without stable IDs edits the sole existing target. The
    // card editor always carries destinationId for existing cards.
    if (destinations.length === 1 && list.length === 1)
      return {...setting, destinationId: destinations[0].destinationId};
    return setting;
  });
}

function validateConnection(settings, protocol) {
  if (protocol === 'iec104Server') {
    if (!literalIp((settings.listenAddress || '').trim()) || !Number.isInteger(settings.port) || settings.port < 1 || settings.port > 65535
      || !Number.isInteger(settings.commonAddress) || settings.commonAddress < 1 || settings.commonAddress > 65535)
      throw Error('请填写有效的 IEC 104 本机监听 IP、端口和公共地址。');
    return;
  }
  if (!literalIp((settings.remoteAddress || '').trim()) || !Number.isInteger(settings.remotePort) || settings.remotePort < 1 || settings.remotePort > 65535
    || !Number.isInteger(settings.stationId) || settings.stationId < 0 || settings.stationId > 65535)
    throw Error('请填写有效的接收端 IP 地址、端口和站号。');
}

function buildDestination(setting, protocol, old, prepared, index, options) {
  const destination = old ? structuredClone(old) : createDestination(protocol, prepared.nodeId);
  if (old && old.protocol !== protocol)
    throw Error('已有转发目标使用其他协议，请在“高级配置与核查”中调整，快捷卡片不会覆盖。');
  if (!old) {
    destination.enabled = true;
    destination.name = setting.name || (options.simulation ? '巡视模拟接收器（候选索引）'
      : protocol === 'iec104Server' ? 'IEC 104 上级转发' : '接收端 UDP 点值');
    if (protocol === 'udpSender') {
      destination.qualityLossPolicy = 'allowWithDiagnostic';
      destination.sendPolicy.mode = 'everyUpdate';
      Object.assign(destination.udpSender, {localAddress: '0.0.0.0', payloadProfileId: 'ev8000.point.v1',
        timestampZone: 'Asia/Shanghai', missingSourceTime: 'sendTime', ackMode: 'none'});
    } else {
      destination.iec104Server.stationTimeZone = 'Asia/Shanghai';
    }
  } else if (typeof setting.name === 'string' && setting.name.trim() && setting.name.trim() !== old.name) {
    destination.name = setting.name.trim();
  }
  if (protocol === 'udpSender') {
    Object.assign(destination.udpSender, {remoteAddress: (setting.remoteAddress || '').trim(),
      remotePort: setting.remotePort, stationId: setting.stationId});
    if (setting.protocol === 'simulation') destination.udpSender.remoteAddress = '127.0.0.1';
  } else {
    Object.assign(destination.iec104Server, {listenAddress: (setting.listenAddress || '').trim(),
      port: setting.port, commonAddress: setting.commonAddress});
  }
  return destination;
}

function validateIndexes(values) {
  if (!Array.isArray(values) || !values.length || new Set(values).size !== values.length
    || values.some(value => !Number.isInteger(value) || value < 0 || value > 65535))
    throw Error('请为每个点填写互不重复的接收端监控索引（0–65535）。');
  return values;
}

function indexesForSetting(prepared, settingsCount, index, indexes, options) {
  if (settingsCount === 1 && Array.isArray(indexes) && indexes.every(value => typeof value === 'number')) {
    if (indexes.length !== prepared.points.length) throw Error('接收端监控索引数量与点位数量不一致。');
    return validateIndexes(indexes);
  }
  if (Array.isArray(indexes) && Array.isArray(indexes[index])) {
    if (indexes[index].length !== prepared.points.length) throw Error('接收端监控索引数量与点位数量不一致。');
    return validateIndexes(indexes[index]);
  }
  const start = options.simulation ? 0 : 1;
  return validateIndexes(prepared.points.map((_, position) => start + position));
}

function buildMappings(destination, prepared, previous, indexes) {
  const previousByPoint = new Map();
  for (const mapping of previous) {
    if (previousByPoint.has(mapping.sourcePointId))
      throw Error(`${destination.name}：原转发映射有重复的源点，请在“高级配置与核查”中核对。`);
    previousByPoint.set(mapping.sourcePointId, mapping);
  }
  const positionByPoint = new Map(prepared.points.map((point, index) => [point.id, index]));
  if ([...previousByPoint.keys()].some(id => !positionByPoint.has(id)))
    throw Error(`${destination.name}：原转发映射包含已移除的源点，请在“高级配置与核查”中核对删除差异。`);
  // An existing target keeps exactly the mappings the detailed editor left on
  // it. Quick save must never silently start forwarding points that were
  // deliberately left out; new points stay unmapped until the operator adds
  // them in the detailed forwarding editor.
  if (previous.length)
    return previous.map(old => {
      const position = positionByPoint.get(old.sourcePointId), point = prepared.points[position];
      if (old.expectedPointType !== point.type)
        throw Error(`点 ${point.name} 的语义已变化，请在“高级配置与核查”中核对。`);
      const mapping = structuredClone(old);
      if (destination.protocol === 'udpSender') mapping.udpAddress.monitorIndex = indexes[position];
      return mapping;
    });
  return prepared.points.map((point, index) => {
    const candidate = createMapping(destination, point, index);
    if (!mappingCanRun(candidate, destination))
      throw Error(`点 ${point.name} 的类型暂不支持快捷转发，请在“高级配置与核查”中核对。`);
    if (destination.protocol === 'iec104Server') {
      const input = point.inputs?.find(item => item.enabled);
      if (!input) throw Error(`点 ${point.name} 没有启用输入，无法生成 IEC 104 映射。`);
      candidate.iec104Address.ioa = input.ioa;
    } else {
      candidate.udpAddress.monitorIndex = indexes[index];
    }
    return candidate;
  });
}

export async function saveQuickForwarding(context, prepared, settings, indexes, makeClient = createForwardingClient, options = {}) {
  if (readPendingForwardingOperation(context))
    throw Error('上次转发保存结果尚未核实，请在“高级配置与核查”中展开“高级转发映射与操作核查”，查询原操作。');
  if (!prepared || prepared.status !== 'ready') throw Error('采集点尚未准备完成，请重新检查。');
  const settingsList = normalizedSettings(settings, prepared.existing);
  const destinations = settingsList.map((setting, index) => {
    const protocol = protocolOf(setting);
    validateConnection(setting, protocol);
    const old = setting.destinationId
      ? prepared.existing?.destinations.find(destination => destination.destinationId === setting.destinationId)
      : null;
    return buildDestination(setting, protocol, old, prepared, index, options);
  });
  const mappings = [];
  destinations.forEach((destination, index) => {
    const previous = (prepared.existing?.mappings || []).filter(mapping => mapping.destinationId === destination.destinationId);
    const pointIndexes = destination.protocol === 'udpSender'
      ? indexesForSetting(prepared, settingsList.length, index, indexes, options)
      : undefined;
    mappings.push(...buildMappings(destination, prepared, previous, pointIndexes));
  });
  const config = {schemaVersion: 2, projectId: context.projectId, destinations, mappings, iec104Ranges: []};
  const errors = validateConfiguration(config);
  if (errors.length) throw Error(errors[0]);
  const operationId = newStableId('operation');
  if (context.isCurrent && !context.isCurrent()) throw Error('工程或会话已切换，未保存转发配置。');
  if (!persistPendingForwardingOperation(context, operationId))
    throw Error('无法记录转发保存操作，请检查浏览器会话存储。');
  try {
    const receipt = await makeClient(context).save(config, prepared.configurationRowVersion, prepared.revisionRowVersion, operationId);
    clearPendingForwardingOperation(context, operationId);
    const udp = destinations.find(destination => destination.protocol === 'udpSender');
    return {count: mappings.length, receipt,
      monitorIndexes: udp ? Object.fromEntries(mappings.filter(mapping => mapping.destinationId === udp.destinationId)
        .map(mapping => [mapping.sourcePointId, mapping.udpAddress.monitorIndex])) : undefined,
      destinations: destinations.map(destination => ({destinationId: destination.destinationId,
        protocol: destination.protocol, name: destination.name,
        mappingCount: mappings.filter(mapping => mapping.destinationId === destination.destinationId).length}))};
  } catch (error) {
    if (error.status !== 0 && error.status !== 502 && !(error.status >= 500))
      clearPendingForwardingOperation(context, operationId);
    else throw Error('转发草稿保存结果未知，请在“高级配置与核查”中展开“高级转发映射与操作核查”查询原操作，确认前不要重复保存。');
    throw error;
  }
}

// Deleting every forwarding card is an explicit operator action: write an empty
// configuration instead of leaving stale destinations in the draft.
export async function clearQuickForwarding(context, makeClient = createForwardingClient) {
  if (readPendingForwardingOperation(context))
    throw Error('上次转发保存结果尚未核实，请在“高级配置与核查”中展开“高级转发映射与操作核查”，查询原操作。');
  const client = makeClient(context), draft = await client.draft();
  if (!draft.configuration.destinations.length && !draft.configuration.mappings.length)
    return {status: 'empty', count: 0};
  const configuration = {schemaVersion: 2, projectId: context.projectId, destinations: [], mappings: [], iec104Ranges: []};
  const errors = validateConfiguration(configuration);
  if (errors.length) throw Error(errors[0]);
  const operationId = newStableId('operation');
  if (context.isCurrent && !context.isCurrent()) throw Error('工程或会话已切换，未保存转发配置。');
  if (!persistPendingForwardingOperation(context, operationId))
    throw Error('无法记录转发保存操作，请检查浏览器会话存储。');
  try {
    const receipt = await client.save(configuration, draft.configurationRowVersion, draft.revisionRowVersion, operationId);
    clearPendingForwardingOperation(context, operationId);
    return {status: 'cleared', count: 0, receipt, destinations: []};
  } catch (error) {
    if (error.status !== 0 && error.status !== 502 && !(error.status >= 500))
      clearPendingForwardingOperation(context, operationId);
    else throw Error('转发草稿保存结果未知，请在“高级配置与核查”中展开“高级转发映射与操作核查”查询原操作，确认前不要重复保存。');
    throw error;
  }
}

function indexMapFromCandidates(prepared, candidates, previousMappings, options) {
  const previous = new Map();
  for (const mapping of previousMappings) {
    const value = mapping.udpAddress?.monitorIndex;
    if (value !== undefined) previous.set(mapping.sourcePointId, value);
  }
  const used = new Set(), result = new Map();
  for (const candidate of candidates) {
    const previousValue = previous.get(candidate.pointId), explicit = candidate.monitorIndex;
    if (previousValue !== undefined && explicit !== undefined && previousValue !== explicit)
      throw Error(`点 ${candidate.name || candidate.pointId} 的接收端索引由 ${previousValue} 变为 ${explicit}，请核对；未重排原映射。`);
    if (explicit !== undefined && (!Number.isInteger(explicit) || explicit < 0 || explicit > 65535))
      throw Error('点表中的接收端监控索引无效。');
    const value = previousValue ?? explicit;
    if (value !== undefined) {
      if (used.has(value)) throw Error('点表索引与已有转发索引冲突，请核对。');
      used.add(value);
      result.set(candidate.pointId, value);
    }
  }
  let next = options.simulation ? 0 : 1;
  for (const candidate of candidates) {
    if (result.has(candidate.pointId)) continue;
    while (used.has(next)) next++;
    if (next > 65535) throw Error('接收端监控索引已用尽。');
    result.set(candidate.pointId, next);
    used.add(next++);
  }
  return result;
}

// Use the planner's original file/row order, not the point-ID-sorted API order.
// Refuse to guess when the saved source set and the planned rows differ.
export async function generateQuickForwarding(context, settings, candidates, makeClient = createForwardingClient) {
  const settingsList = Array.isArray(settings) ? settings : [settings];
  const prepared = await prepareQuickForwarding(context, makeClient, {updateExisting: true});
  if (!Array.isArray(candidates) || candidates.length !== prepared.points.length)
    throw Error('点表与转发源点数量不一致，请在“高级配置与核查”中核对。');
  const ids = new Set(candidates.map(candidate => candidate?.pointId));
  if (ids.size !== candidates.length || prepared.points.some(point => !ids.has(point.id)))
    throw Error('点表与转发源点不一致，请在“高级配置与核查”中核对。');
  const normalized = normalizedSettings(settingsList, prepared.existing);
  const indexLists = normalized.map(setting => {
    if (protocolOf(setting) !== 'udpSender') return undefined;
    const old = setting.destinationId
      ? prepared.existing?.destinations.find(destination => destination.destinationId === setting.destinationId)
      : null;
    const previous = (prepared.existing?.mappings || []).filter(mapping => mapping.destinationId === old?.destinationId);
    const map = indexMapFromCandidates(prepared, candidates, previous, {simulation: setting.protocol === 'simulation'});
    return prepared.points.map(point => map.get(point.id));
  });
  const singleIndexes = normalized.length === 1 && !Array.isArray(indexLists[0]);
  return {status: 'saved', ...await saveQuickForwarding(context, prepared, normalized,
    singleIndexes ? indexLists[0] : indexLists, makeClient, {})};
}

// Enabled only by a validated, explicitly scoped local test deployment.
export async function generateSimulationForwarding(context, simulation, makeClient = createForwardingClient) {
  if (!simulation || simulation.projectId !== context.projectId || simulation.remoteAddress !== '127.0.0.1'
    || !Number.isInteger(simulation.remotePort) || simulation.remotePort < 1 || simulation.remotePort > 65535 || typeof simulation.nodeId !== 'string')
    throw Error('本机模拟设置与当前工程不匹配，未生成转发配置。');
  const prepared = await prepareQuickForwarding(context, makeClient);
  if (prepared.status === 'existing') return prepared;
  if (prepared.nodeId !== simulation.nodeId) throw Error('采集点不属于本机模拟节点，未生成转发配置。');
  return {status: 'saved', ...await saveQuickForwarding(context, prepared,
    {protocol: 'simulation', remoteAddress: '127.0.0.1', remotePort: simulation.remotePort, stationId: 0},
    prepared.points.map((_, index) => index), makeClient, {simulation: true})};
}
