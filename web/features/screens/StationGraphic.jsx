import React from 'react';
import {stationSymbolMap} from './station/catalog.mjs';
import {FireDevices} from './station/FireDevices.jsx';
import {EnvironmentSafety} from './station/EnvironmentSafety.jsx';
import {ElectricalCondition} from './station/ElectricalCondition.jsx';
import {SecondaryProcess} from './station/SecondaryProcess.jsx';
import {resolveStationDeviceStyle} from './station/device-style.mjs';

// Fixed original geometry; state resolution and authorization stay outside the renderer.
export function StationGraphic({element: e, state, contactState = 'static', compact = false, statuses = {}}) {
  const symbol = stationSymbolMap.get(e.kind);
  if (!symbol) return null;
  const unknown = '#64748b';
  const actualContact = compact ? 'static' : contactState;
  const observed = !compact && Boolean(e.binding);
  const contactUnknown = symbol.contact && ['unknown', 'intermediate', 'invalid'].includes(actualContact);
  const ink = contactUnknown || observed && state?.status !== 'current' ? unknown : observed && state?.color ? state.color : e.stroke || '#334155';
  const fill = e.fill || symbol.defaults.fill;
  const palette = resolveStationDeviceStyle({kind: e.kind, element: e, state: compact ? undefined : state,
    observed, unknown});
  const p = {ink, fill, unknown, observed, palette, line: {stroke: ink, strokeWidth: e.strokeWidth ?? 2, fill: 'none',
    strokeLinecap: 'round', strokeLinejoin: 'round', vectorEffect: 'non-scaling-stroke'}};
  const body = symbol.category === 'fire' ? <FireDevices kind={e.kind} p={p} element={e} state={compact ? undefined : state} />
    : ['environment','security'].includes(symbol.category) ? <EnvironmentSafety kind={e.kind} p={p} />
    : ['secondary','process'].includes(symbol.category) ? <SecondaryProcess kind={e.kind} p={p} contactState={actualContact} />
      : <ElectricalCondition kind={e.kind} p={p} contactState={actualContact} statuses={compact ? {} : statuses} />;
  const width = Math.max(.001, Number(e.width) || symbol.width), height = Math.max(.001, Number(e.height) || symbol.height);
  const scale = Math.min(width / symbol.viewWidth, height / symbol.viewHeight);
  const dx = (width - symbol.viewWidth * scale) / 2, dy = (height - symbol.viewHeight * scale) / 2;
  return <g data-station-kind={e.kind} data-station-version="1"
    data-station-status={compact || !e.binding ? 'static' : state?.status || 'unknown'}>
    <g transform={`translate(${dx} ${dy}) scale(${scale})`}>{body}</g>
  </g>;
}
