// Preview an explicit, ordered selection without changing the original mappings.
export function previewIec104Numbering(mappings, destinationId, mappingIds, start, ranges = []) {
  if (!Number.isInteger(start) || start < 1 || start > 0xffffff) throw Error('输出起始 IOA 须为 1–16777215 的整数。');
  if (!mappingIds.length || new Set(mappingIds).size !== mappingIds.length) throw Error('请勾选本页需要重新编号的点。');
  if (start + mappingIds.length - 1 > 0xffffff) throw Error('编号范围超过 IEC 104 地址上限。');
  const byId = new Map(mappings.map(mapping => [mapping.mappingId, mapping]));
  const chosen = new Set(mappingIds);
  const occupied = new Set(mappings.filter(mapping => mapping.destinationId === destinationId && !chosen.has(mapping.mappingId) && mapping.iec104Address).map(mapping => mapping.iec104Address.ioa));
  return mappingIds.map((id, index) => {
    const mapping = byId.get(id), ioa = start + index;
    if (!mapping || mapping.destinationId !== destinationId || !mapping.iec104Address) throw Error('所选转发点已变化，请重新选择。');
    if (occupied.has(ioa) || ranges.some(range => range.destinationId === destinationId && ioa >= range.firstOutputIoa && ioa <= range.firstOutputIoa + range.lastInputIoa - range.firstInputIoa)) throw Error(`输出 IOA ${ioa} 与当前目标已有地址或区间冲突。`);
    return {mappingId: id, oldIoa: mapping.iec104Address.ioa, ioa};
  });
}
