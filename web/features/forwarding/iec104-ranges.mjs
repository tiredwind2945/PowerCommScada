export function withIec104Ranges(configuration, ranges) {
  const result = {...configuration};
  if (ranges.length) {result.schemaVersion = 2; result.iec104Ranges = ranges;}
  else {result.schemaVersion = 1; delete result.iec104Ranges;}
  return result;
}
export function rangePreview(ranges, points, destinationId) {
  const rows = [];
  for (const point of points) for (const input of point.inputs || []) for (const range of ranges) {
    if (range.destinationId !== destinationId || input.channelId !== range.sourceChannelId || input.typeId !== range.sourceTypeId || input.ioa < range.firstInputIoa || input.ioa > range.lastInputIoa) continue;
    rows.push({pointId: point.id, name: point.name, rangeId: range.rangeId, inputIoa: input.ioa, outputIoa: range.firstOutputIoa + input.ioa - range.firstInputIoa, outputTypeId: range.outputTypeId});
    if (rows.length === 100) return rows;
  }
  return rows;
}
export function rangeIssues(configuration, validId) {
  const ranges = configuration.iec104Ranges || [], errors = [], ids = new Set();
  if (ranges.length > 256) errors.push('IEC 104 区间最多 256 条。');
  let capacity = configuration.mappings.length;
  const overlap = (a,b,c,d) => a<=d && c<=b;
  for (const [index,range] of ranges.entries()) {
    const destination=configuration.destinations.find(d=>d?.destinationId===range?.destinationId);
    const fields=['rangeId','destinationId','sourceChannelId','sourceTypeId','firstInputIoa','lastInputIoa','firstOutputIoa','outputTypeId','enabled'];
    if (!range || Object.keys(range).length!==fields.length || !fields.every(key=>Object.hasOwn(range,key)) || !validId(range.rangeId) || ids.has(range.rangeId) || !validId(range.sourceChannelId) || destination?.protocol!=='iec104Server' || typeof range.enabled!=='boolean' || ![1,13,30,36].includes(range.sourceTypeId) || !([1,30].includes(range.sourceTypeId)?[1,30]:[13,36]).includes(range.outputTypeId) || !['firstInputIoa','lastInputIoa','firstOutputIoa'].every(key=>Number.isInteger(range[key]) && range[key]>0 && range[key]<=16777215) || range.lastInputIoa<range.firstInputIoa || range.firstOutputIoa+range.lastInputIoa-range.firstInputIoa>16777215) {errors.push('IEC 104 区间身份、类型或 IOA 范围无效。');continue;}
    ids.add(range.rangeId);capacity+=range.lastInputIoa-range.firstInputIoa+1;
    const end=range.firstOutputIoa+range.lastInputIoa-range.firstInputIoa;
    if(configuration.mappings.some(m=>m?.destinationId===range.destinationId && m.iec104Address && overlap(range.firstOutputIoa,end,m.iec104Address.ioa,m.iec104Address.ioa)))errors.push('区间与逐点映射的出口地址重叠。');
    for(const other of ranges.slice(0,index)) if(other?.destinationId===range.destinationId) {
      if(overlap(range.firstOutputIoa,end,other.firstOutputIoa,other.firstOutputIoa+other.lastInputIoa-other.firstInputIoa))errors.push('IEC 104 出口区间重叠。');
      if(other.sourceChannelId===range.sourceChannelId && other.sourceTypeId===range.sourceTypeId && overlap(range.firstInputIoa,range.lastInputIoa,other.firstInputIoa,other.lastInputIoa))errors.push('同一出口的来源区间重叠。');
    }
  }
  if(capacity>100000)errors.push('区间地址跨度与逐点映射合计超过十万点。');
  return errors;
}
