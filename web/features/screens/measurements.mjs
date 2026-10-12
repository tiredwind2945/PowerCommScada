import {displayState} from './model.mjs';

// Numeric geometry is separate from exact text. Unsafe integers remain visible
// as exact values in the renderer, but cannot silently become rounded samples.
export function measurementValue(reading) {
  const state = reading?.state;
  if (!reading?.confirmed || state?.availability !== 'current') return null;
  const q = state.point?.quality;
  if (!q || q.validity !== 'good' || q.freshness !== 'fresh' || q.test || q.substituted) return null;
  const value = state.point?.value;
  if (value?.kind === 'float64') return Number.isFinite(value.value) ? value.value : null;
  if (['int64', 'uint64'].includes(value?.kind)) {
    if (typeof value.value !== 'string' || !(value.kind === 'uint64' ? /^(0|[1-9][0-9]*)$/ : /^-?(0|[1-9][0-9]*)$/).test(value.value)) return null;
    const integer = BigInt(value.value);
    return integer >= BigInt(Number.MIN_SAFE_INTEGER) && integer <= BigInt(Number.MAX_SAFE_INTEGER) ? Number(integer) : null;
  }
  if (value?.kind === 'decimal') {
    // Only the plot coordinate is approximate; displayState retains exact text.
    if (typeof value.coefficient !== 'string' || !/^-?(0|[1-9][0-9]*)$/.test(value.coefficient)
      || !Number.isInteger(value.scale) || value.scale < 0 || value.scale > 18) return null;
    const n = Number(value.coefficient) / 10 ** value.scale;
    return Number.isFinite(n) && Math.abs(n) <= Number.MAX_SAFE_INTEGER ? n : null;
  }
  return null;
}

export function measurementRatio(element, reading) {
  const value = measurementValue(reading), range = element.range;
  if (value === null || !range || !Number.isFinite(range.minimum) || !Number.isFinite(range.maximum)
    || range.minimum >= range.maximum) return null;
  return Math.max(0, Math.min(1, (value - range.minimum) / (range.maximum - range.minimum)));
}

// 64 updates per point, bounded to the already-authorized 32 subscriptions.
// Reconnect, resync, stale or failed-quality updates discard the old trail.
export function advanceMeasurementReadings(previous, next) {
  const result = {};
  for (const [key, reading] of Object.entries(next)) {
    const old = previous[key], numeric = measurementValue(reading);
    let trail = [];
    if (numeric !== null) {
      trail = old?.confirmed && measurementValue(old) !== null ? [...(old.trail || [])] : [];
      if (old?.state !== reading.state || !trail.length) {
        const point = reading.state.point;
        trail.push({value: numeric, raw: structuredClone(point.value), sourceTime: point.sourceTime ?? null,
          receivedTime: point.receivedTime ?? null, quality: structuredClone(point.quality)});
      }
      trail = trail.slice(-64);
    }
    result[key] = {...reading, trail};
  }
  return result;
}

export function measurementText(element, reading) {
  if (!element.binding) return '—';
  return displayState(element, reading?.state, reading?.confirmed ?? false).text;
}
