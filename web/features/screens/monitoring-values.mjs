import {measurementValue, measurementText} from './measurements.mjs';

// A valid raw value may still be unsuitable for an approximate SVG coordinate.
// measurementValue keeps unsafe integers out of geometry; text stays exact.
export function monitoringNumeric(element, reading, compact = false) {
  return !compact && element.binding?.property === 'value' ? measurementValue(reading) : null;
}

export function monitoringRatio(element, reading, compact = false) {
  const value = monitoringNumeric(element, reading, compact), range = element.range;
  if (value === null || !range || !Number.isFinite(range.minimum) || !Number.isFinite(range.maximum)
    || range.minimum >= range.maximum) return null;
  if (value <= range.minimum) return 0;
  if (value >= range.maximum) return 1;
  const scale = Math.max(1, Math.abs(range.minimum), Math.abs(range.maximum));
  return (value / scale - range.minimum / scale) / (range.maximum / scale - range.minimum / scale);
}

export function monitoringText(element, reading, compact = false) {
  return compact || !element.binding ? element.text || '—' : measurementText(element, reading);
}

export function monitoringBand(element, reading, compact = false) {
  const value = monitoringNumeric(element, reading, compact);
  if (value === null) return 'unknown';
  return element.zones && value >= element.zones.danger ? 'danger'
    : element.zones && value >= element.zones.warning ? 'warning' : 'normal';
}

export function flowDirection(element, reading, compact = false) {
  const value = monitoringNumeric(element, reading, compact), mode = element.flow?.mode || 'forward';
  // Explicit direction is a static illustration until a value is bound. An
  // unconfirmed bound value cannot appear as a live directional indication.
  const direction = element.binding && !compact && value === null ? 'unknown'
    : mode === 'value' ? value === null ? 'unknown' : value > 0 ? 'forward' : value < 0 ? 'reverse' : 'zero'
      : ['forward', 'reverse', 'both'].includes(mode) ? mode : 'unknown';
  return {direction, value, animated: !!element.flow?.animated && !compact && !!element.binding
    && value !== null && value !== 0 && ['forward', 'reverse', 'both'].includes(direction)};
}

// SVG uses two elliptical segments for a full circle (one identical-endpoint
// arc would disappear). All endpoints stay within the element's local bounds.
export function monitoringArc(cx, cy, rx, ry, startAngle, spanAngle) {
  const point = angle => ({x: cx + rx * Math.cos(angle * Math.PI / 180),
    y: cy + ry * Math.sin(angle * Math.PI / 180)});
  const start = point(startAngle), sweep = spanAngle > 0 ? 1 : 0;
  if (Math.abs(spanAngle) >= 360) {
    const middle = point(startAngle + spanAngle / 2);
    return `M ${start.x} ${start.y} A ${rx} ${ry} 0 0 ${sweep} ${middle.x} ${middle.y} A ${rx} ${ry} 0 0 ${sweep} ${start.x} ${start.y}`;
  }
  const end = point(startAngle + spanAngle);
  return `M ${start.x} ${start.y} A ${rx} ${ry} 0 ${Math.abs(spanAngle) > 180 ? 1 : 0} ${sweep} ${end.x} ${end.y}`;
}
