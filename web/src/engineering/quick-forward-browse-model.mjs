// A displayed address must come from a single enabled input; otherwise its
// meaning is ambiguous and cannot be used as an ordering key.
export function draftPointAddress(point) {
  if (point.sourceKind === 'calculated') return {address: null, channelId: '', label: '计算点'};
  const enabled = point.inputs.filter(input => input.enabled);
  if (enabled.length > 1) return {address: null, channelId: '', label: '多重绑定'};
  if (!enabled.length) return {address: null, channelId: '', label: '未绑定'};
  return {address: enabled[0].ioa, channelId: enabled[0].channelId, label: String(enabled[0].ioa)};
}

export function sortDraftPointRows(rows) {
  const compareText = (a, b) => a < b ? -1 : a > b ? 1 : 0;
  return rows.map(row => ({...row, binding: draftPointAddress(row.point)})).sort((a, b) => {
    const aa = a.binding.address, bb = b.binding.address;
    if (aa === null && bb !== null) return 1;
    if (aa !== null && bb === null) return -1;
    if (aa !== null && aa !== bb) return aa - bb;
    return compareText(a.binding.channelId, b.binding.channelId) || compareText(a.point.id, b.point.id);
  });
}
