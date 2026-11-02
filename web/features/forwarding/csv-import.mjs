import {createMapping, mappingCanRun, sourceEligibility, validateConfiguration, validId} from './model.mjs';

// Only the current, version-checked source page can provide an identity match.
// CSV intentionally excludes quoted fields and embedded newlines: addresses and
// stable IDs do not need them, and ambiguous input is rejected as a whole.
export function importForwardingCsv({configuration, destinationId, points, text, sourceVersion, revisionVersion}) {
  if (!revisionVersion || sourceVersion !== revisionVersion) throw Error('来源点版本与当前草稿不一致，请重新读取源点。');
  const destination = configuration?.destinations?.find(item => item.destinationId === destinationId);
  if (!destination || !validId(destination.nodeId)) throw Error('请先选择目标并明确执行节点。');
  if (!['iec104Server', 'udpSender'].includes(destination.protocol)) throw Error('当前仅支持 IEC 104 和 UDP 转发点表导入。');
  if (typeof text !== 'string' || text.includes('"') || text.includes('\0')) throw Error('点表包含不支持的引号或控制字符。');
  const lines = text.replace(/^\uFEFF/, '').split(/\r\n|\n/);
  if (lines.at(-1) === '') lines.pop();
  const expected = destination.protocol === 'iec104Server' ? 'pointId,ioa,typeId' : 'pointId,key';
  if (lines[0] !== expected) throw Error(`表头须为 ${expected}。`);
  if (lines.length < 2 || lines.length > 513 || lines.some(line => !line || line.includes('\r'))) throw Error('点表须包含 1 至 512 行，且不得包含空行。');
  if (!Array.isArray(points)) throw Error('请先读取当前草稿源点。');
  const sourceMap = new Map();
  for (const point of points) {
    if (!validId(point.id) || sourceMap.has(point.id)) throw Error('当前源点页存在无效或重复身份，请重新读取。');
    sourceMap.set(point.id, point);
  }
  const existing = configuration.mappings.filter(mapping => mapping.destinationId === destinationId);
  const used = new Set(existing.map(mapping => mapping.sourcePointId));
  const additions = [];
  for (let index = 1; index < lines.length; index++) {
    const fields = lines[index].split(','), row = index + 1;
    if (fields.length !== (destination.protocol === 'iec104Server' ? 3 : 2) || fields.some(value => value !== value.trim() || /[\u0000-\u001f\u007f]/.test(value))) throw Error(`第 ${row} 行列数或字段格式无效。`);
    const [id, address, type] = fields, point = sourceMap.get(id);
    if (!validId(id) || !point) throw Error(`第 ${row} 行的逻辑点 ID 未在当前已读取源点页中找到。`);
    if (used.has(id)) throw Error(`第 ${row} 行的逻辑点已映射或在文件中重复。`);
    if (!sourceEligibility(point, destination.nodeId).eligible) throw Error(`第 ${row} 行的源点不属于所选节点或来源不可用。`);
    const mapping = createMapping(destination, point);
    if (destination.protocol === 'iec104Server') {
      if (!/^[1-9][0-9]*$/.test(address) || !/^(1|13|30|36)$/.test(type) || Number(address)>16777215 || !([1,30].includes(mapping.iec104Address.typeId) ? [1,30] : [13,36].includes(mapping.iec104Address.typeId) ? [13,36] : []).includes(Number(type))) throw Error(`第 ${row} 行的 IOA 或类型与源点和当前执行器不匹配。`);
      mapping.iec104Address = {ioa:Number(address),typeId:Number(type)};
    } else {
      if (!address || address.length>128) throw Error(`第 ${row} 行的 UDP 输出键无效。`);
      mapping.udpAddress = {key:address};
    }
    if (!mappingCanRun(mapping,destination)) throw Error(`第 ${row} 行当前执行器不支持该类型。`);
    used.add(id); additions.push(mapping);
  }
  const result = structuredClone(configuration);
  result.mappings.push(...additions);
  const errors = validateConfiguration(result);
  if (errors.length) throw Error(`未导入：${errors.join(' ')}`);
  return {configuration:result,count:additions.length};
}
