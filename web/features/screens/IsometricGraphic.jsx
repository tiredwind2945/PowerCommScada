import React from 'react';
import {isometricSymbolMap} from './isometric/catalog.mjs';
import {PrimaryDevices} from './isometric/PrimaryDevices.jsx';
import {StationDevices} from './isometric/StationDevices.jsx';
import {resolveIsometricPalette} from './isometric/materials.mjs';
import {statusLabel} from './presentation.mjs';
export function IsometricGraphic({element: e, state, contactState = 'static', compact = false}) {
  const symbol = isometricSymbolMap.get(e.kind);
  if (!symbol) return null;
  const palette = resolveIsometricPalette(e), actualContact = compact ? 'static' : contactState;
  const observed = !compact && Boolean(e.binding);
  const body = symbol.category === 'primary' ? <PrimaryDevices kind={e.kind} palette={palette} contactState={actualContact} />
    : <StationDevices kind={e.kind} palette={palette} contactState={actualContact} />;
  const visualState = symbol.contact ? actualContact : !observed ? 'static' : state?.status === 'current' ? 'current' : 'unknown';
  const badge = symbol.contact ? ({closed: '合', open: '分', unknown: '?'}[actualContact]) : observed && state?.status !== 'current' ? '待' : null;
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
