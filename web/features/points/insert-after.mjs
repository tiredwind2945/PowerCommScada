// Insert in the canonical list, not in a filtered/page-sized view.
export function insertAfter(items, item, matches) {
  if (!matches) return [...items, item];
  const index=items.findIndex(matches);
  if(index<0)throw Error('参考点已变化，请重新选择后再插入。');
  return [...items.slice(0,index+1),item,...items.slice(index+1)];
}
