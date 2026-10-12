import React from 'react';
import {measurementRatio, measurementValue, measurementText} from './measurements.mjs';

export function MeasurementGraphic({element: e, reading, color, compact = false}) {
  const numericReading = e.binding?.property === 'value' && !compact ? reading : undefined;
  const w = e.width, h = e.height, ratio = measurementRatio(e, numericReading);
  const text = compact ? '—' : measurementText(e, reading);
  const stroke = {stroke: color, strokeWidth: e.strokeWidth, fill: 'none', vectorEffect: 'non-scaling-stroke', strokeLinecap: 'round'};
  const caption = (label, x, y, size = 10, anchor = 'start') => <text x={x} y={y} fill={color} fontSize={Math.min(size, w / Math.max(1, String(label ?? '').length) * 1.4)} textAnchor={anchor}><title>{label}</title>{label}</text>;
  if (e.kind === 'bar') {
    return <g data-measurement-kind="bar" data-ratio={ratio ?? 'unknown'}>
      <rect x={0} y={h * .4} width={w} height={h * .22} rx={h * .11} fill="#e9eef5" />
      {ratio !== null && <rect x={0} y={h * .4} width={w * ratio} height={h * .22} rx={h * .11} fill={color} />}
      {caption(text, w / 2, h * .28, Math.min(20, h * .25), 'middle')}
      {caption(e.range?.minimum, 0, h * .9, Math.min(11, h * .14))}
      {caption(e.range?.maximum, w, h * .9, Math.min(11, h * .14), 'end')}
    </g>;
  }
  if (e.kind === 'gauge') {
    const r = Math.min(w, h) * .36, circumference = 2 * Math.PI * r;
    return <g data-measurement-kind="gauge" data-ratio={ratio ?? 'unknown'}>
      <circle cx={w / 2} cy={h / 2} r={r} stroke="#e9eef5" strokeWidth={Math.min(w, h) * .07} fill="none" />
      {ratio !== null && <circle cx={w / 2} cy={h / 2} r={r} stroke={color} strokeWidth={Math.min(w, h) * .07}
        fill="none" strokeLinecap="round" strokeDasharray={`${circumference * ratio} ${circumference}`}
        transform={`rotate(-90 ${w / 2} ${h / 2})`} />}
      {caption(text, w / 2, h * .52, Math.min(20, w * .13), 'middle')}
      {caption(`${e.range?.minimum}–${e.range?.maximum}`, w / 2, h * .68, Math.min(10, w * .07), 'middle')}
    </g>;
  }
  const samples = measurementValue(numericReading) === null ? [] : numericReading?.trail || [];
  const values = samples.map(item => item.value).filter(Number.isFinite);
  const scale = Math.max(1, ...values.map(value => Math.abs(value)));
  const normalized = values.map(value => value / scale);
  const low = normalized.length ? Math.min(...normalized) : 0, high = normalized.length ? Math.max(...normalized) : 1;
  const pad = Math.max(1e-9, (high - low) * .1, Math.abs(high) * .01);
  const minimum = low - pad, maximum = high + pad;
  const inset = Math.min(8, w * .08);
  const points = samples.filter(sample => Number.isFinite(sample.value)).map((sample, index) => ({x: inset + index / Math.max(1, values.length - 1) * (w - inset * 2),
    y: h * .7 - (sample.value / scale - minimum) / (maximum - minimum) * h * .42}));
  return <g data-measurement-kind="trend" data-sample-count={samples.length}>
    <rect width={w} height={h} rx={Math.min(5, w * .05, h * .05)} fill="#f8fafc" stroke="#dbe3ee" strokeWidth={1} />
    <path d={`M ${inset} ${h * .76} H ${w - inset}`} stroke="#dbe3ee" fill="none" />
    {caption(text, inset, h * .21, Math.min(18, h * .17))}
    {points.length > 1 ? <polyline points={points.map(p => `${p.x},${p.y}`).join(' ')} {...stroke} />
      : points.length === 1 ? <circle cx={points[0].x} cy={points[0].y} r={Math.min(2.5, w * .01, h * .03)} fill={color} />
        : caption('等待有效更新', w / 2, h * .57, Math.min(12, h * .11), 'middle')}
    {caption(compact ? '实时趋势' : `本次连接 · ${samples.length}/64 次更新`, inset, h * .93, Math.min(10, h * .09))}
  </g>;
}
