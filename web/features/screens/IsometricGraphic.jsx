import React from 'react';
import {isometricSymbolMap} from './isometric/catalog.mjs';
import {PrimaryDevices} from './isometric/PrimaryDevices.jsx';
import {StationDevices} from './isometric/StationDevices.jsx';
import {statusLabel} from './presentation.mjs';
function mix(color, target, ratio) {
  if (color === 'none') return 'none';
  const input = /^#[0-9a-f]{6}$/i.test(color) ? color : '#dbe5f1';
  const channel = i => Math.round(parseInt(input.slice(i, i + 2), 16) * (1 - ratio) + parseInt(target.slice(i, i + 2), 16) * ratio).toString(16).padStart(2, '0');
  return `#${channel(1)}${channel(3)}${channel(5)}`;
}
export function IsometricGraphic({element: e, state, contactState = 'static', compact = false}) {
  const symbol = isometricSymbolMap.get(e.kind);
  if (!symbol) return null;
  const base = e.fill;
  const palette = {front: base, side: mix(base, '#4e6680', .27), top: mix(base, '#ffffff', .58),
    accent: e.stroke === 'none' ? '#64748b' : e.stroke, line: e.stroke,
    lineWidth: Math.max(0, e.strokeWidth * .55), dark: '#40546b', insulator: '#b6a799', insulatorDark: '#776a60'};
  const body = symbol.category === 'primary' ? <PrimaryDevices kind={e.kind} palette={palette} contactState={contactState} />
    : <StationDevices kind={e.kind} palette={palette} contactState={contactState} />;
  const visualState = symbol.contact ? contactState : !e.binding ? 'static' : state?.status === 'current' ? 'current' : 'unknown';
  const badge = symbol.contact ? ({closed: '合', open: '分', unknown: '?'}[contactState]) : e.binding && state?.status !== 'current' ? '待' : null;
  const badgeColor = visualState === 'unknown' ? '#64748b' : state?.color || e.stroke;
  return <g data-isometric-kind={e.kind} data-equipment-state={visualState} data-template-version="1">
    <g transform={`scale(${e.width / symbol.viewWidth} ${e.height / symbol.viewHeight})`}>
      {body}
      {!compact && badge && <g data-iso-status={visualState}><rect x={199} y={10} width={29} height={23} rx={6} fill={badgeColor} />
        <text x={213.5} y={22} dominantBaseline="middle" textAnchor="middle" fill="#ffffff" fontSize={11} fontWeight="600">{badge}</text>
        <title>{visualState === 'unknown' ? `${symbol.contact ? '开合状态未知 · ' : ''}${statusLabel(state?.status)}` : state?.text || badge}</title></g>}
      {!compact && e.binding && !symbol.contact && state?.status === 'current' && <circle data-iso-status="current" cx={214} cy={21} r={5} fill={badgeColor}><title>{state.text}</title></circle>}
    </g>
  </g>;
}
