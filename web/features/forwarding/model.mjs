import {fitsForwardControlPoints,forwardControlPointCapacityIssue,maxForwardControlActions,maxForwardControlRoutes} from './control-capacity.mjs';
import {rangeIssues} from './iec104-ranges.mjs';
export const protocolLabels = {iec104Server: 'IEC 60870-5-104 服务端', modbusTcpServer: 'Modbus TCP 服务端（只读）', udpSender: 'UDP 点流发送'};
export const pointLabels = {single_point: '单点状态', double_point: '双点状态', analog: '模拟量', counter: '累计量'};
export const sendModeLabels = {onChange: '变化发送', everyUpdate: '每次更新发送', periodic: '周期发送', changeOrPeriodic: '变化或周期发送'};
export const validId = value => typeof value === 'string' && /^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$(?![\s\S])/.test(value);
export const validVersion = value => typeof value === 'string' && /^(0|[1-9][0-9]*)$(?![\s\S])/.test(value) && value.length <= 20 && BigInt(value) <= 18446744073709551615n;
const exact = (value, fields) => value && typeof value === 'object' && !Array.isArray(value) && Object.keys(value).length === fields.length && fields.every(field => Object.hasOwn(value, field));
const integer = (value, minimum, maximum) => Number.isInteger(value) && value >= minimum && value <= maximum;
const finite = value => typeof value === 'number' && Number.isFinite(value);
const text = (value, maximum, empty = false) => typeof value === 'string' && (empty || value.trim().length > 0) && value.trim() === value && value.length <= maximum && !/[\u0000-\u001f\u007f]/.test(value);
export function literalIp(value) {
  if (!text(value, 255) || value.trim() !== value) return false;
  if (/^(0|[1-9][0-9]{0,2})(\.(0|[1-9][0-9]{0,2})){3}$(?![\s\S])/.test(value)) return value.split('.').every(part => Number(part) <= 255);
  if (!value.includes(':') || /[^0-9a-fA-F:.]/.test(value)) return false;
  try { return new URL(`http://[${value}]/`).hostname.startsWith('['); } catch { return false; }
}
export function validAllowedClientAddresses(value) {
  if (!Array.isArray(value) || value.length < 1 || value.length > 64) return false;
  const normalized = new Set();
  for (const address of value) {
    if (!literalIp(address) || address === '0.0.0.0' || address === '::' || /^ff/i.test(address)
      || (!address.includes(':') && Number(address.split('.')[0]) >= 224)) return false;
    let canonical; try { canonical = new URL(`http://${address.includes(':') ? `[${address}]` : address}/`).hostname; } catch { return false; }
    if (normalized.has(canonical)) return false;
    normalized.add(canonical);
  }
  return true;
}
export function newStableId(prefix) { return `${prefix}-${globalThis.crypto.randomUUID()}`; }
export const emptyConfiguration = projectId => ({schemaVersion: 2, projectId, destinations: [], mappings: [], iec104Ranges: []});

export function createDestination(protocol = 'iec104Server', nodeId = '') {
  const config = protocol === 'iec104Server' ? {listenAddress: '0.0.0.0', port: 2404, commonAddress: 1, maximumConnections: 4, independentSessions: false, interrogationEnabled: true, clockSynchronizationEnabled: false, stationTimeZone: 'UTC'} :
    protocol === 'modbusTcpServer' ? {listenAddress: '127.0.0.1', port: 502, defaultUnitId: 1, maximumConnections: 16, writePolicy: 'reject'} :
      {remoteAddress: '127.0.0.1', remotePort: 9000, localAddress: '127.0.0.1', localPort: 0, payloadProfileId: 'powercomm.point.v1', maximumDatagramBytes: 1400, batchWindowMs: 5, maximumPointsPerBatch: 64, ackMode: 'none', ackTimeoutMs: 1000, maximumRetries: 2, maximumPendingBatches: 256};
  return {destinationId: newStableId('destination'), name: '新转发目标', nodeId, enabled: false, protocol, [protocol]: config,
    qualityLossPolicy: 'reject', sendPolicy: {mode: 'onChange', deadband: 0, intervalMs: 1000, durable: false}};
}

function integerMeasurement(point) {
  if (point.type !== 'analog') return false;
  if (point.sourceKind === 'calculated') return point.valueType === 'int64';
  const input = point.inputs?.find(input => input.enabled);
  return input?.mmsType === 'integer' || [11, 12, 35].includes(input?.typeId);
}

export function sourceCanRun(point, destination) {
  const input = point.inputs?.find(input => input.enabled);
  if (destination.protocol === 'iec104Server')
    return point.type === 'single_point' || point.type === 'double_point'
      || point.type === 'counter' && [15,37].includes(input?.typeId)
      || point.type === 'analog' && (!integerMeasurement(point) || [11,12,35].includes(input?.typeId));
  return point.type!=='counter' && (destination.protocol !== 'udpSender'
    || destination.udpSender?.payloadProfileId !== 'ev8000.point.v1' || ['single_point','analog'].includes(point.type));
}

export function iec104TypesForSource(point) {
  if (!point||!sourceCanRun(point,{protocol:'iec104Server'})) return [];
  const input=point.inputs?.find(input=>input.enabled);
  if(point.type==='single_point')return [1,30];
  if(point.type==='double_point')return input?.typeId===31?[3,31]:[3];
  if(point.type==='counter')return input?.typeId===37?[15,37]:[15];
  if(integerMeasurement(point))return input?.typeId===35?[11,35]:[11];
  return [13,36];
}
export function createMapping(destination, point, index = 0) {
  const integerAnalog = integerMeasurement(point);
  const input = point.inputs?.find(input => input.enabled);
  // MMS has no guaranteed source timestamp, and its integer width may exceed int16.
  const untimed = input?.protocol === 'iec61850' || [1, 9, 13, 21].includes(input?.typeId);
  const address = destination.protocol === 'iec104Server' ? {iec104Address: {ioa: index + 1, typeId: point.type === 'single_point' ? (untimed ? 1 : 30) : point.type === 'double_point' ? (input?.typeId===31?31:3) : point.type==='counter' ? (input?.typeId===37?37:15) : integerAnalog ? (input?.typeId===35?35:11) : (untimed ? 13 : 36)}} :
    destination.protocol === 'modbusTcpServer' ? {modbusAddress: {unitId: destination.modbusTcpServer.defaultUnitId, table: point.type === 'single_point' ? 'discreteInput' : 'inputRegister', offset: index * 4, valueEncoding: point.type === 'single_point' ? 'boolean' : point.type === 'double_point' ? 'uint16' : integerAnalog ? 'int16' : 'float64', registerCount: point.type === 'single_point' || point.type === 'double_point' || integerAnalog ? 1 : 4, wordOrder: 'mostSignificantFirst', byteOrder: 'bigEndian'}} :
      {udpAddress: {key: point.id, ...(destination.udpSender?.payloadProfileId === 'ev8000.point.v1' ? {monitorIndex: 0} : {})}};
  const mapping = {mappingId: newStableId('mapping'), destinationId: destination.destinationId, sourcePointId: point.id, expectedPointType: point.type, enabled: true, operation: 'direct', scale: 1, offset: 0, ...address};
  if(point.sourceKind==='calculated')mapping.sourceKind='calculated';
  if (!sourceCanRun(point, destination) || !mappingCanRun(mapping, destination)) mapping.enabled = false;
  return mapping;
}

export function mappingCanRun(mapping, destination) {
  if (destination.protocol === 'udpSender' && destination.udpSender?.payloadProfileId === 'ev8000.point.v1') return ['single_point','analog'].includes(mapping.expectedPointType) && mapping.operation === 'direct';
  return destination.protocol==='iec104Server' ? [1,3,11,13,15,30,31,35,36,37].includes(mapping.iec104Address?.typeId)
    && !(mapping.sourceKind==='calculated'&&[3,11,15,31,35,37].includes(mapping.iec104Address.typeId)) : mapping.expectedPointType!=='counter';
}
function configurationControlIssues(value) {
  const points=value.controlPoints??[];
  if(Object.hasOwn(value,'controlPoints')&&!Array.isArray(value.controlPoints)||points.length>maxForwardControlActions) return ['采集控制点格式或数量无效。'];
  const modes=Object.hasOwn(value,'acquisitionControlModes')?value.acquisitionControlModes:undefined;
  if(modes!==undefined&&(!modes||typeof modes!=='object'||Array.isArray(modes)
    ||!Object.keys(modes).length||Object.keys(modes).length>256
    ||Object.entries(modes).some(([key,mode])=>!validId(key)||!['direct','selectBeforeExecute'].includes(mode))))
    return ['采集通道或控制方式无效。'];
  const targets=new Map();
  for(const t of points){
    if(!validId(t?.targetId)||targets.has(t.targetId)||!validId(t.nodeId)||!validId(t.pointId)
      ||t.enabled!==false||t.approvalRequired!==true||t.configRevision!=='forwarding-config-only'||t.executionMode!=='protocol'
      ||!['open','close','setpoint'].includes(t.action)||!validId(t.protocolControl?.channelId)
      ||t.protocolControl.typeId!==(t.action==='setpoint'?50:45))return ['采集控制点身份、类型或状态无效。'];
    if(modes&&Object.hasOwn(modes,t.protocolControl.channelId)
      &&t.protocolControl.selectBeforeExecute!==(modes[t.protocolControl.channelId]==='selectBeforeExecute'))
      return ['控制点执行方式与采集通道设置不一致。'];
    targets.set(t.targetId,t);
  }
  if(!fitsForwardControlPoints(points))return [forwardControlPointCapacityIssue];
  const controls=value.controlMappings??[];
  if(!Array.isArray(controls)||controls.length>maxForwardControlRoutes||Object.hasOwn(value,'controlMappings')&&!Array.isArray(value.controlMappings)) return ['遥控遥调映射格式或数量无效。'];
  const commandAddresses=new Set(), iec104=new Map(value.destinations.filter(d=>d?.protocol==='iec104Server').map(d=>[d.destinationId,d]));
  for(const row of controls){
    const key=JSON.stringify([row?.destinationId,row?.ioa,row?.action]);
    if(!exact(row,['destinationId','targetId','action','ioa'])||!iec104.has(row.destinationId)||!targets.has(row.targetId)
      ||targets.get(row.targetId).action!==row.action||targets.get(row.targetId).nodeId!==iec104.get(row.destinationId).nodeId
      ||!['open','close','setpoint'].includes(row.action)||!integer(row.ioa,1,0xffffff)||commandAddresses.has(key))
      return ['遥控遥调映射的转发目标、动作或地址无效或重复。'];
    commandAddresses.add(key);
  }
  return [];
}

export function configurationRuntimeIssues(value) {
  const issues=configurationControlIssues(value);
  if(issues.length)return issues;
  for (const destination of value.destinations) {
    if (!destination.enabled) continue;
    if (destination.protocol === 'modbusTcpServer' && destination.qualityLossPolicy !== 'allowWithDiagnostic') issues.push(`${destination.name}：Modbus 无质量与源时标字段。启用前请显式选择允许并诊断质量损失，或保持目标停用。`);
    for (const mapping of value.mappings.filter(item => item.destinationId === destination.destinationId && item.enabled)) if (!mappingCanRun(mapping, destination)) issues.push(`${destination.name}：输出类型或来源不适用，请核对采集协议和点型。`);
  }
  return [...new Set(issues)];
}

export function sourceEligibility(point, nodeId = '') {
  if (!pointLabels[point.type]) return {eligible: false, reason: '当前转发切片不支持该源类型'};
  const reasons = {disabled: '采集来源已停用', unbound: '没有已登记来源', ambiguous: '存在多个启用来源', unsupported: '当前采集协议或源语义尚不支持转发'};
  if (point.sourceStatus !== 'active') return {eligible: false, reason: reasons[point.sourceStatus] || '来源状态尚未核验'};
  if(point.sourceKind==='calculated'){if(!['boolean','int64','float64'].includes(point.valueType)||point.inputs?.length||!validId(nodeId))return {eligible:false,reason:'计算来源需冻结定义与明确执行节点'};return {eligible:true,nodeId,sourceKind:'calculated'};}
  const writers = point.inputs?.filter(input => input.enabled) || [];
  if (writers.length !== 1) return {eligible: false, reason: writers.length ? '存在多个启用来源' : '没有启用来源'};
  const supportedTypes = point.type === 'single_point' ? [1, 2, 30] : point.type === 'double_point' ? [3, 4, 31] : point.type==='counter' ? [15,37] : [9, 10, 11, 12, 13, 14, 21, 34, 35, 36];
  if (writers[0].protocol==="iec61850" ? (writers[0].mmsType==="integer"?"analog":writers[0].mmsType)!==point.type : !supportedTypes.includes(writers[0].typeId)) return {eligible: false, reason: '源协议类型与逻辑点语义不匹配'};
  if (!validId(writers[0].nodeId)) return {eligible: false, reason: '来源执行节点尚未核验'};
  if (nodeId && writers[0].nodeId !== nodeId) return {eligible: false, reason: '源点属于其他执行节点'};
  return {eligible: true, nodeId: writers[0].nodeId, channelId: writers[0].channelId};
}

export function validateConfiguration(value) {
  const errors = [];
  if (!exact(value, ['schemaVersion', 'projectId', 'destinations', 'mappings', 'iec104Ranges', ...['controlPoints','controlMappings','acquisitionControlModes'].filter(key=>Object.hasOwn(value||{},key))]) || value.schemaVersion !== 2 || !Array.isArray(value.iec104Ranges) || !validId(value.projectId) || !Array.isArray(value.destinations) || !Array.isArray(value.mappings)) return ['转发配置的结构或工程范围无效。'];
  if (value.destinations.length > 100 || value.mappings.length > 200000) errors.push('转发目标或映射数量超过当前限制。');
  errors.push(...rangeIssues(value, validId));
  errors.push(...configurationControlIssues(value));
  const destinations = new Map(), mappings = new Set(), addresses = new Map(), endpointKeys = new Set();
  for (const destination of value.destinations) {
    const prefix = destination?.name || '转发目标';
    if (!destination || !Object.hasOwn(protocolLabels, destination.protocol) || !exact(destination, ['destinationId', 'name', 'nodeId', 'enabled', 'protocol', destination.protocol, 'qualityLossPolicy', 'sendPolicy']) || !validId(destination.destinationId) || !text(destination.name, 128) || typeof destination.enabled !== 'boolean' || (destination.nodeId !== '' && !validId(destination.nodeId)) || destination.enabled && (!validId(destination.nodeId) || destination.nodeId === 'unassigned') || !['allowWithDiagnostic', 'reject'].includes(destination.qualityLossPolicy)) { errors.push(`${prefix}：目标身份、节点或协议无效。`); continue; }
    if (destinations.has(destination.destinationId)) errors.push('转发目标身份重复。');
    destinations.set(destination.destinationId, destination);
    const send = destination.sendPolicy;
    if (!exact(send, ['mode', 'deadband', 'intervalMs', 'durable']) || !Object.hasOwn(sendModeLabels, send.mode) || !finite(send.deadband) || send.deadband < 0 || !integer(send.intervalMs, 100, 86400000) || send.durable !== false) errors.push(`${prefix}：发送策略无效。当前仅支持非持久转发。`);
    const config = destination[destination.protocol];
    let configValid = false;
    if (destination.protocol === 'iec104Server') configValid = exact(config, ['listenAddress', 'port', 'commonAddress', 'maximumConnections', 'independentSessions', 'interrogationEnabled', 'clockSynchronizationEnabled', 'stationTimeZone',...(Object.hasOwn(config||{},'allowedClientAddresses')?['allowedClientAddresses']:[])]) && (!Object.hasOwn(config,'allowedClientAddresses')||validAllowedClientAddresses(config.allowedClientAddresses)) && literalIp(config.listenAddress) && integer(config.port, 1, 65535) && integer(config.commonAddress, 1, 65535) && integer(config.maximumConnections, 1, 64) && typeof config.independentSessions === 'boolean' && typeof config.interrogationEnabled === 'boolean' && config.clockSynchronizationEnabled === false && text(config.stationTimeZone, 128);
    if (destination.protocol === 'modbusTcpServer') configValid = exact(config, ['listenAddress', 'port', 'defaultUnitId', 'maximumConnections', 'writePolicy']) && literalIp(config.listenAddress) && integer(config.port, 1, 65535) && integer(config.defaultUnitId, 1, 247) && integer(config.maximumConnections, 1, 64) && config.writePolicy === 'reject';
    if (destination.protocol === 'udpSender') {
      const patrol = config?.payloadProfileId === 'ev8000.point.v1';
      configValid = exact(config, ['remoteAddress', 'remotePort', 'localAddress', 'localPort', 'payloadProfileId', 'maximumDatagramBytes', 'batchWindowMs', 'maximumPointsPerBatch', 'ackMode', 'ackTimeoutMs', 'maximumRetries', 'maximumPendingBatches', ...(patrol ? ['stationId', 'timestampZone', 'missingSourceTime'] : [])]) && literalIp(config.remoteAddress) && integer(config.remotePort, 1, 65535) && literalIp(config.localAddress) && integer(config.localPort, 0, 65535) && (config.payloadProfileId === 'powercomm.point.v1' || patrol && integer(config.stationId, 0, 65535) && text(config.timestampZone, 128) && ['sendTime', 'reject'].includes(config.missingSourceTime) && config.ackMode === 'none' && destination.qualityLossPolicy === 'allowWithDiagnostic') && integer(config.maximumDatagramBytes, 256, 65507) && integer(config.batchWindowMs, 0, 1000) && integer(config.maximumPointsPerBatch, 1, 512) && ['none', 'required'].includes(config.ackMode) && integer(config.ackTimeoutMs, 100, 60000) && integer(config.maximumRetries, 0, 10) && integer(config.maximumPendingBatches, 1, 4096);
    }
    if (!configValid) errors.push(`${prefix}：协议连接参数无效；控制与写入保持关闭。`);
    if (destination.nodeId && configValid) {
      const key = destination.protocol === 'udpSender' ? `${destination.nodeId}/udp/${config.localAddress}/${config.localPort}` : `${destination.nodeId}/tcp/${config.listenAddress}/${config.port}`;
      if (destination.protocol !== 'udpSender' || config.localPort !== 0) { if (endpointKeys.has(key)) errors.push('同节点转发目标的监听端口冲突。'); endpointKeys.add(key); }
    }
  }
  const listeners = [...destinations.values()].filter(destination => destination.nodeId && destination.protocol !== 'udpSender');
  for (let left = 0; left < listeners.length; left++) for (let right = left + 1; right < listeners.length; right++) {
    const a = listeners[left], b = listeners[right], ac = a[a.protocol], bc = b[b.protocol];
    const wildcard = address => address === '0.0.0.0' || address === '::';
    if (a.nodeId === b.nodeId && ac?.port === bc?.port && (ac?.listenAddress === bc?.listenAddress || wildcard(ac?.listenAddress) || wildcard(bc?.listenAddress))) errors.push('同节点转发目标的监听端口冲突。');
  }
  const counts = new Map();
  for (const mapping of value.mappings) {
    const destination = destinations.get(mapping?.destinationId), addressKey = destination?.protocol === 'iec104Server' ? 'iec104Address' : destination?.protocol === 'modbusTcpServer' ? 'modbusAddress' : 'udpAddress';
    if (!destination || !exact(mapping, ['mappingId', 'destinationId', 'sourcePointId', 'expectedPointType', 'enabled', 'operation', 'scale', 'offset', addressKey,...(Object.hasOwn(mapping,'sourceKind')?['sourceKind']:[])]) || (Object.hasOwn(mapping,'sourceKind')&&!['acquired','calculated'].includes(mapping.sourceKind)) || !validId(mapping.mappingId) || !validId(mapping.sourcePointId) || !Object.hasOwn(pointLabels, mapping.expectedPointType) || typeof mapping.enabled !== 'boolean' || !['direct', 'scaleOffset', 'boolInvert'].includes(mapping.operation) || !finite(mapping.scale) || !finite(mapping.offset)) { errors.push('映射的身份、目标、源类型或转换无效。'); continue; }
    if (mappings.has(mapping.mappingId)) errors.push('映射稳定身份重复。');
    mappings.add(mapping.mappingId);
    counts.set(destination.destinationId, (counts.get(destination.destinationId) || 0) + 1);
    if (counts.get(destination.destinationId) > 200000) errors.push(`${destination.name}：映射超过 200000 个。`);
    if (mapping.expectedPointType==='counter'&&(destination.protocol!=='iec104Server'||mapping.sourceKind==='calculated')) errors.push('累计量当前仅支持 IEC 104 采集到 IEC 104 输出。');
    if (mapping.operation === 'boolInvert' && mapping.expectedPointType !== 'single_point' || mapping.operation === 'scaleOffset' && mapping.expectedPointType !== 'analog' || mapping.operation !== 'scaleOffset' && (mapping.scale !== 1 || mapping.offset !== 0)) errors.push('转换必须符合源点类型；直接映射与单点取反保持比例 1、偏移 0。');
    const address = mapping[addressKey];
    if (destination.protocol === 'iec104Server') {
      const types = mapping.expectedPointType === 'single_point' ? [1, 30] : mapping.expectedPointType === 'double_point' ? [3,31] : mapping.expectedPointType==='counter' ? [15,37] : [11,13,35,36];
      if (!exact(address, ['ioa', 'typeId']) || !integer(address.ioa, 1, 16777215) || !types.includes(address.typeId) || mapping.operation === 'scaleOffset' && ![13,36].includes(address.typeId)) errors.push('IEC 104 输出必须匹配源语义，带时标类型需要有效源时标，IOA 从 1 开始。');
      else { const key = `${destination.destinationId}/ioa/${address.ioa}`; if (addresses.has(key)) errors.push('同目标 IEC 104 输出 IOA 重复。'); addresses.set(key, mapping.mappingId); }
    } else if (destination.protocol === 'modbusTcpServer') {
      const widths = {boolean: 1, uint16: 1, int16: 1, uint32: 2, int32: 2, float64: 4};
      const bit = ['coil', 'discreteInput'].includes(address?.table);
      const compatible = mapping.expectedPointType === 'single_point' ? address?.valueEncoding === 'boolean' : mapping.expectedPointType === 'double_point' ? address?.valueEncoding === 'uint16' : ['int16', 'int32', 'float64'].includes(address?.valueEncoding);
      if (!exact(address, ['unitId', 'table', 'offset', 'valueEncoding', 'registerCount', 'wordOrder', 'byteOrder']) || !integer(address.unitId, 1, 247) || !['coil', 'discreteInput', 'inputRegister', 'holdingRegister'].includes(address.table) || !integer(address.offset, 0, 65535) || !Object.hasOwn(widths, address.valueEncoding) || address.registerCount !== widths[address.valueEncoding] || address.offset + address.registerCount > 65536 || !['mostSignificantFirst', 'leastSignificantFirst'].includes(address.wordOrder) || !['bigEndian', 'littleEndian'].includes(address.byteOrder) || !compatible || bit && address.valueEncoding !== 'boolean' || mapping.operation === 'scaleOffset' && address.valueEncoding !== 'float64') errors.push('Modbus 表、编码、寄存器宽度或范围与源类型不匹配。');
      else for (let index = address.offset; index < address.offset + address.registerCount; index++) { const key = `${destination.destinationId}/${address.unitId}/${address.table}/${index}`; if (addresses.has(key)) errors.push('同目标 Modbus 地址范围重叠。'); addresses.set(key, mapping.mappingId); }
    } else {
      const patrol = destination.udpSender.payloadProfileId === 'ev8000.point.v1';
      if (!exact(address, ['key', ...(patrol ? ['monitorIndex'] : [])]) || !text(address.key, 128) || patrol && (!integer(address.monitorIndex, 0, 65535) || !['single_point', 'analog'].includes(mapping.expectedPointType) || mapping.operation !== 'direct')) errors.push('UDP 输出键或巡视监控索引、点类型无效。');
      else {
        const key = `${destination.destinationId}/udp/${address.key}`; if (addresses.has(key)) errors.push('同目标 UDP 输出键重复。'); addresses.set(key, mapping.mappingId);
        if (patrol) {const indexKey = `${destination.destinationId}/monitor/${address.monitorIndex}`; if (addresses.has(indexKey)) errors.push('同目标巡视监控索引重复。'); addresses.set(indexKey, mapping.mappingId);}
      }
    }
  }
  if (new TextEncoder().encode(JSON.stringify(value)).length > 128 * 1024 * 1024) errors.push('转发配置超过 128 MiB。');
  return [...new Set(errors)];
}
