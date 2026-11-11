import {kindLabel} from './model.mjs';
const collator = new Intl.Collator('zh-CN', {numeric:true, sensitivity:'base'});
export function sortPointDirectory(points, {key = 'ordinal', direction = 'ascending'} = {}, offset = 0) {
  const rows = points.map((point, index) => ({...point, displayOrdinal:offset + index + 1}));
  const sign = direction === 'descending' ? -1 : 1;
  return rows.sort((a,b) => {
    if (key === 'ordinal') return sign * (a.displayOrdinal-b.displayOrdinal);
    const left = key === 'type' ? kindLabel(a.valueKind) : String(a[key] || '');
    const right = key === 'type' ? kindLabel(b.valueKind) : String(b[key] || '');
    if (!left || !right) return left ? -1 : right ? 1 : a.displayOrdinal-b.displayOrdinal;
    return sign * collator.compare(left,right) || a.displayOrdinal-b.displayOrdinal;
  });
}
