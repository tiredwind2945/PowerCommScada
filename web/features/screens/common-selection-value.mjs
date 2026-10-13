/** JSON-value equality: object field order is irrelevant; array order is meaningful. */
export function semanticEqual(left, right) {
  if (Object.is(left, right)) return true;
  if (left === null || right === null || typeof left !== 'object' || typeof right !== 'object') return false;
  if (Array.isArray(left) || Array.isArray(right)) return Array.isArray(left) && Array.isArray(right)
    && left.length === right.length && left.every((item, index) => semanticEqual(item, right[index]));
  const leftKeys = Object.keys(left), rightKeys = Object.keys(right);
  return leftKeys.length === rightKeys.length && leftKeys.every(key => Object.hasOwn(right, key)
    && semanticEqual(left[key], right[key]));
}

export function commonSelectionValue(items, keyOrSelector) {
  if (!items.length) return {value: undefined, mixed: false, empty: true};
  const select = typeof keyOrSelector === 'function' ? keyOrSelector : item => item[keyOrSelector];
  const value = select(items[0]);
  const mixed = items.slice(1).some(item => !semanticEqual(value, select(item)));
  return {value: mixed ? undefined : value, mixed, empty: false};
}
