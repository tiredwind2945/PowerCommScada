import React from 'react';
import {equipmentBadges} from './equipment-status.mjs';
import {formatPointTime, qualityLabel} from './presentation.mjs';

const shortRoles = {racking: '手车', earthing: '接地', trip: '跳闸', storedEnergy: '储能', local: '就地', blocked: '闭锁', maintenance: '检修', alarm: '告警'};
const shortMeaning = {rackedIn: '工作', rackedOut: '移出', test: '试验', earthed: '接地', open: '断开', active: '置位', inactive: '未置位'};
export function equipmentBadgeLayout(element, reading, readings, statuses) {
  const quality = equipmentBadges(element, reading, readings);
  const entries = Object.entries(statuses);
  const header = quality.length ? Math.min(20, element.height * .16) : 0;
  const rail = entries.length ? element.width * .34 : 0;
  return {quality, entries, header, rail, bodyWidth: element.width - rail,
    bodyHeight: Math.max(.001, element.height - header)};
}

export function EquipmentBadges({element, reading, readings, statuses}) {
  const layout = equipmentBadgeLayout(element, reading, readings, statuses);
  if (!layout.quality.length && !layout.entries.length) return null;
  const w = element.width, h = element.height;
  const qualityWidth = w / Math.max(1, layout.quality.length);
  const rowHeight = Math.min(23, layout.bodyHeight / Math.max(1, layout.entries.length));
  return <g className="sc-equipment-badges">
    {layout.quality.map((badge, index) => <g key={badge.key} data-equipment-badge={badge.key} transform={`translate(${index * qualityWidth} 0)`}>
      <title>{badge.text}</title>
      <rect width={Math.max(.1, qualityWidth - Math.min(2, qualityWidth * .1))} height={layout.header} rx={Math.min(3, layout.header / 4)} fill="#ffffff" stroke={badge.color} strokeWidth={.8} vectorEffect="non-scaling-stroke" />
      <text x={qualityWidth / 2} y={layout.header / 2} textAnchor="middle" dominantBaseline="middle" fill={badge.color}
        fontSize={Math.min(10, layout.header * .6, qualityWidth / (badge.text.length + 1))}>{badge.text}</text>
    </g>)}
    {layout.entries.map(([key, state], index) => <g key={key} data-equipment-badge={key}
      transform={`translate(${w - layout.rail} ${layout.header + index * rowHeight})`}>
      <title>{`${state.label}：${state.text}\n${qualityLabel(state.quality)}\n源时间：${formatPointTime(state.sourceTime)}\n接收时间：${formatPointTime(state.receivedTime)}`}</title>
      <rect x={Math.min(2, layout.rail * .08)} width={Math.max(.1, layout.rail - Math.min(2, layout.rail * .08))}
        height={rowHeight * .85} rx={Math.min(3, rowHeight / 5)} fill="#ffffff" stroke={state.color} strokeWidth={.8} vectorEffect="non-scaling-stroke" />
      <text x={layout.rail / 2} y={rowHeight * .43} textAnchor="middle" dominantBaseline="middle" fill={state.color}
        fontSize={Math.min(10, rowHeight * .5, layout.rail / 8)}>{`${shortRoles[key]}·${state.status === 'unknown' ? '?' : shortMeaning[state.meaning] || '未知'}`}</text>
    </g>)}
  </g>;
}
