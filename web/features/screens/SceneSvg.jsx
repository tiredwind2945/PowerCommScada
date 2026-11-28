import {collectorDetailIds} from './collector.mjs';
import React, { useId, memo } from 'react';
import {CadBackgroundSvg} from './CadBackgroundSvg.jsx';
import {StationGraphic} from './StationGraphic.jsx';
import {stationSymbolMap} from './station/catalog.mjs';
import {stationContactState, discreteMeaning, equipmentStatuses} from './equipment-status.mjs';
import {EquipmentBadges, equipmentBadgeLayout} from './EquipmentBadges.jsx';
import { displayState, kinds } from './model.mjs';
import { elementBounds, resizeHandles, selectedElementIds, selectionBounds } from './geometry.mjs';
import { formatPointTime, qualityLabel, statusLabel } from './presentation.mjs';
import { drawiconCatalog } from './assets/drawicon-catalog.mjs';
import { DrawiconGraphic } from './DrawiconGraphic.jsx';
import { MeasurementGraphic } from './MeasurementGraphic.jsx';
import {IsometricGraphic} from './IsometricGraphic.jsx';
import {isometricSymbolMap} from './isometric/catalog.mjs';
import {MonitoringGraphic} from './MonitoringGraphic.jsx';
import {monitoringSymbolMap} from './monitoring-catalog.mjs';
import {surfaceGradient} from './surface-fill.mjs';
import {sceneCanvasHeight} from './scene-viewport.mjs';

const labels = Object.fromEntries(kinds.map(({kind, label}) => [kind, label]));
const drawiconSymbols = new Map(drawiconCatalog.symbols.map(symbol => [symbol.kind, symbol]));
const handleLocation = (box, handle) => ({
  x: handle.includes('w') ? box.left : handle.includes('e') ? box.right : (box.left + box.right) / 2,
  y: handle.includes('n') ? box.top : handle.includes('s') ? box.bottom : (box.top + box.bottom) / 2,
});
const handleCursor = {nw: 'nwse-resize', se: 'nwse-resize', ne: 'nesw-resize', sw: 'nesw-resize',
  n: 'ns-resize', s: 'ns-resize', e: 'ew-resize', w: 'ew-resize'};

export function ElementGraphic({element: e, reading, resource, compact = false, dense = false, showTerminals = false, readings = {}, paintId}) {
  const state = e.binding ? displayState(e, reading?.state, reading?.confirmed ?? false) : null;
  const color = state?.color || e.stroke;
  const w = e.width, h = e.height;
  const statuses = compact ? {} : equipmentStatuses(e, readings);
  const stationSymbol = stationSymbolMap.get(e.kind);
  const showBadges = !compact && (stationSymbol || Object.keys(e.statusBindings || {}).length > 0);
  const badgeLayout = showBadges ? equipmentBadgeLayout(e, reading, readings, statuses) : null;
  const gradient = surfaceGradient(e), gradientId = paintId || `sc-surface-${e.id}`;
  const shape = {stroke: color, strokeWidth: e.strokeWidth, strokeLinecap: 'round', strokeLinejoin: 'round',
    fill: e.binding && e.fill !== 'none' ? color : gradient ? `url(#${gradientId})` : e.fill,
    vectorEffect: 'non-scaling-stroke'};
  const switchKind = ['breaker', 'disconnector', 'earthingSwitch', 'loadSwitch', 'drawiconSwitch',
    'drawiconDisconnector', 'drawiconEarthSwitch', 'drawiconTruckSwitch', 'drawiconBusTieSwitch'].includes(e.kind) || isometricSymbolMap.get(e.kind)?.contact || stationSymbol?.contact;
  const switchValue = reading?.state?.point?.value;
  const contactKey = String(switchValue?.kind === 'enumeration' ? switchValue.code : switchValue?.value);
  const contactSourceSupported = !isometricSymbolMap.get(e.kind)?.contact || ['singlePoint', 'doublePoint', 'enumeration'].includes(switchValue?.kind);
  // Analog display bindings carry values; only a state binding can indicate a contact position.
  const configuredContact = switchKind && e.binding?.states?.some(mapping => mapping.meaning)
    ? discreteMeaning(e.binding, compact ? undefined : reading) : null;
  const mappedContact = ['open', 'closed'].includes(configuredContact) ? configuredContact
    : configuredContact === 'earthed' && ['earthingSwitch', 'drawiconEarthSwitch', 'isoEarthingSwitch'].includes(e.kind) ? 'closed' : 'unknown';
  const contactState = ['breaker','disconnector'].includes(e.kind) && e.bindingSlot && e.binding?.property === 'state' && e.binding.states?.length === 0
    ? 'unknown' : compact && isometricSymbolMap.has(e.kind) ? 'static' : stationSymbol?.contact ? stationContactState(e, compact ? undefined : reading)
    : configuredContact ? mappedContact : !e.binding ? (e.bindingSlot ? 'unknown' : 'static') : e.binding.property !== 'state' || state?.status !== 'current' || !contactSourceSupported ? 'unknown'
    : ['true', 'on', '1', 'closed'].includes(contactKey) ? 'closed'
      : ['false', 'off', '0', 'open'].includes(contactKey) ? 'open' : 'unknown';
  const contactShape = {...shape, stroke: contactState === 'unknown' ? '#64748b' : color, fill: 'none'};
  const closed = contactState === 'closed';
  const uncertainContact = switchKind && ['unknown', 'intermediate', 'invalid'].includes(contactState);
  const captionColor = uncertainContact ? '#64748b' : color;
  const captionText = uncertainContact ? contactState === 'intermediate' || state?.status === 'intermediate' ? '中间位'
    : contactState === 'invalid' || state?.status === 'indeterminate' ? '矛盾／异常位' : '位置未知' : state?.text;
  const displayText = state?.text ?? (e.text || (compact ? e.kind === 'value' ? '123.4' : 'Aa' : ''));
  let graphic;
  const symbol = drawiconSymbols.get(e.kind);
  if (stationSymbol) {
    graphic = <g transform={`translate(0 ${badgeLayout?.header || 0})`}><StationGraphic element={badgeLayout ? {...e, width: badgeLayout.bodyWidth, height: badgeLayout.bodyHeight} : e} state={state} contactState={contactState} compact={compact} statuses={statuses} /></g>;
  } else if (monitoringSymbolMap.has(e.kind)) {
    graphic = <MonitoringGraphic element={e.fillGradient && ['polygon', 'roundRectangle'].includes(e.kind) ? {...e, fill: shape.fill} : e}
      reading={reading} state={state} color={color} compact={compact} showTerminals={showTerminals} />;
  } else if (isometricSymbolMap.has(e.kind)) {
    graphic = <IsometricGraphic element={e} state={state} contactState={contactState} compact={compact} />;
  } else if (['bar', 'gauge', 'trend'].includes(e.kind)) {
    graphic = <MeasurementGraphic element={e} reading={reading} color={color} compact={compact} />;
  } else if (symbol) {
    graphic = <DrawiconGraphic symbol={symbol} element={e} color={switchKind && contactState === 'unknown' ? '#64748b' : color}
      contactState={contactState} showTerminals={showTerminals} compact={compact} />;
  } else switch (e.kind) {
    case 'rectangle':
      graphic = <rect width={w} height={h} rx={Math.min(8, h / 5)} {...shape} />;
      break;
    case 'ellipse':
    case 'indicator':
      graphic = <><ellipse cx={w / 2} cy={h / 2} rx={w / 2} ry={h / 2} {...shape} fill={e.kind === 'indicator' ? state?.color || e.fill : shape.fill} />
        {e.kind === 'indicator' && <ellipse cx={w / 2} cy={h / 2} rx={w * .33} ry={h * .33} fill="none" stroke={color} strokeWidth="1" opacity=".32" />}</>;
      break;
    case 'text':
    case 'value': {
      const units = [...displayText].reduce((n, char) => n + (char.charCodeAt(0) > 255 ? 1 : .62), 0);
      const fontSize = Math.max(9, Math.min(e.kind === 'value' ? 32 : 24, h * .62, (w - 8) / Math.max(1, units)));
      graphic = <text x={4} y={h / 2} fill={color} dominantBaseline="middle" fontSize={fontSize}
        fontWeight={e.kind === 'value' ? 650 : h >= 38 ? 600 : 400} style={{fontVariantNumeric: 'tabular-nums'}}>{displayText}</text>;
      break;
    }
    case 'wire':
      graphic = <polyline points={e.points.map(p => `${p.x},${p.y}`).join(' ')} {...shape} fill="none" />;
      break;
    case 'busbar':
      graphic = <path d={`M 0 ${h / 2} H ${w}`} {...shape} strokeWidth={Math.max(5, e.strokeWidth)} strokeLinecap="square" />;
      break;
    case 'breaker':
      graphic = <><path d={`M ${w / 2} 0 V ${h * .28} M ${w / 2} ${h * .72} V ${h}`} {...contactShape} />
        <rect x={w * .2} y={h * .28} width={w * .6} height={h * .44} {...contactShape} fill={closed ? color : 'none'} />
        {contactState === 'unknown' ? <text x={w / 2} y={h / 2} fill="#64748b" textAnchor="middle" dominantBaseline="middle" fontSize={Math.min(w, h) * .35}>?</text>
          : <path d={`M ${w * .34} ${h * .39} L ${w * .66} ${h * .61} M ${w * .66} ${h * .39} L ${w * .34} ${h * .61}`}
            {...shape} stroke={closed ? '#ffffff' : color} fill="none" />}</>;
      break;
    case 'disconnector':
      graphic = <><path d={`M ${w / 2} 0 V ${h * .3} M ${w / 2} ${h * .7} V ${h}`} {...contactShape} />
        {contactState === 'unknown' ? <text x={w * .7} y={h * .5} fill="#64748b" textAnchor="middle" dominantBaseline="middle" fontSize={Math.min(w, h) * .35}>?</text>
          : <path d={`M ${w / 2} ${h * .7} L ${closed ? w / 2 : w * .82} ${h * .3}`} {...contactShape} />}
        <circle cx={w / 2} cy={h * .3} r={Math.max(2, w * .055)} {...contactShape} fill={contactShape.stroke} />
        <circle cx={w / 2} cy={h * .7} r={Math.max(2, w * .055)} {...contactShape} fill={contactShape.stroke} /></>;
      break;
    case 'earthingSwitch':
      graphic = <><path d={`M ${w / 2} 0 V ${h * .24} M ${w / 2} ${h * .57} V ${h * .74}
          M ${w * .16} ${h * .74} H ${w * .84} M ${w * .29} ${h * .86} H ${w * .71} M ${w * .41} ${h * .98} H ${w * .59}`}
        {...contactShape} />
        <circle cx={w / 2} cy={h * .24} r={Math.min(w, h) * .045} {...contactShape} />
        <circle cx={w / 2} cy={h * .57} r={Math.min(w, h) * .045} {...contactShape} />
        {contactState === 'unknown' ? <text x={w * .67} y={h * .44} fill="#64748b" textAnchor="middle"
          dominantBaseline="middle" fontSize={Math.min(w, h) * .32}>?</text>
          : <path d={`M ${w / 2} ${h * .57} L ${contactState === 'closed' ? w / 2 : w * .82} ${h * .24}`} {...contactShape} />}</>;
      break;
    case 'loadSwitch':
      graphic = <><path d={`M ${w / 2} 0 V ${h * .27} M ${w / 2} ${h * .73} V ${h}
          M ${w * .32} ${h * .27} H ${w * .68}`} {...contactShape} />
        <circle cx={w / 2} cy={h * .73} r={Math.min(w, h) * .045} {...contactShape} />
        <path d={`M ${w * .23} ${h * .42} C ${w * .08} ${h * .68} ${w * .27} ${h * .82} ${w * .54} ${h * .81}`}
          {...contactShape} strokeDasharray="2 2" />
        {contactState === 'unknown' ? <text x={w * .68} y={h * .51} fill="#64748b" textAnchor="middle"
          dominantBaseline="middle" fontSize={Math.min(w, h) * .32}>?</text>
          : <path d={`M ${w / 2} ${h * .73} L ${contactState === 'closed' ? w / 2 : w * .82} ${h * .27}`} {...contactShape} />}</>;
      break;
    case 'fuse':
      graphic = <><path d={`M ${w / 2} 0 V ${h} M ${w * .25} ${h * .27} H ${w * .75} V ${h * .73} H ${w * .25} Z`}
        {...shape} fill="none" /></>;
      break;
    case 'currentTransformer': {
      const radius = Math.min(w * .27, h * .23);
      graphic = <><path d={`M ${w * .4} 0 V ${h} M ${w * .4 + radius * .9} ${h * .42} H ${w * .94}
          M ${w * .4 + radius * .9} ${h * .58} H ${w * .94}`} {...shape} fill="none" />
        <circle cx={w * .4} cy={h * .5} r={radius} {...shape} fill="none" />
        <path d={`M ${w * .72} ${h * .42} V ${h * .58}`} {...shape} fill="none" /></>;
      break;
    }
    case 'voltageTransformer': {
      const radius = Math.min(w * .29, h * .22);
      graphic = <><path d={`M ${w * .42} 0 V ${h * .37 - radius} M ${w * .42} ${h * .63 + radius} V ${h}
          M ${w * .42 + radius * .87} ${h * .53} H ${w * .96} M ${w * .42 + radius * .87} ${h * .73} H ${w * .96}`}
        {...shape} fill="none" />
        <circle cx={w * .42} cy={h * .37} r={radius} {...shape} fill="none" />
        <circle cx={w * .42} cy={h * .63} r={radius} {...shape} fill="none" /></>;
      break;
    }
    case 'threeWindingTransformer': {
      const radius = Math.min(w * .23, h * .22);
      graphic = <><path d={`M ${w * .5} 0 V ${h * .34 - radius} M ${w * .32} ${h * .62 + radius} V ${h}
          M ${w * .68} ${h * .62 + radius} V ${h}`} {...shape} fill="none" />
        <circle cx={w * .5} cy={h * .34} r={radius} {...shape} fill="none" />
        <circle cx={w * .32} cy={h * .62} r={radius} {...shape} fill="none" />
        <circle cx={w * .68} cy={h * .62} r={radius} {...shape} fill="none" /></>;
      break;
    }
    case 'capacitor':
      graphic = <path d={`M ${w / 2} 0 V ${h * .43} M ${w * .16} ${h * .43} H ${w * .84}
        M ${w * .16} ${h * .57} H ${w * .84} M ${w / 2} ${h * .57} V ${h}`} {...shape} fill="none" />;
      break;
    case 'reactor':
      graphic = <path d={`M ${w / 2} 0 V ${h * .23}
        C ${w * .91} ${h * .23} ${w * .91} ${h * .41} ${w / 2} ${h * .41}
        C ${w * .91} ${h * .41} ${w * .91} ${h * .59} ${w / 2} ${h * .59}
        C ${w * .91} ${h * .59} ${w * .91} ${h * .77} ${w / 2} ${h * .77} V ${h}`}
        {...shape} fill="none" />;
      break;
    case 'surgeArrester':
      graphic = <><path d={`M ${w / 2} 0 V ${h * .24} M ${w / 2} ${h * .76} V ${h}`}
        {...shape} fill="none" />
        <rect x={w * .28} y={h * .24} width={w * .44} height={h * .52} {...shape} fill="none" />
        <path d={`M ${w * .37} ${h * .32} L ${w * .63} ${h * .43} L ${w * .37} ${h * .57} L ${w * .63} ${h * .68}`}
          {...shape} fill="none" /></>;
      break;
    case 'battery':
      graphic = <><path d={`M ${w / 2} 0 V ${h * .28} M ${w * .13} ${h * .28} H ${w * .87}
          M ${w * .28} ${h * .4} H ${w * .72} M ${w * .13} ${h * .6} H ${w * .87}
          M ${w * .28} ${h * .72} H ${w * .72} M ${w / 2} ${h * .72} V ${h}`}
        {...shape} fill="none" />
        <path d={`M ${w * .77} ${h * .1} H ${w * .93} M ${w * .85} ${h * .04} V ${h * .16}
          M ${w * .77} ${h * .9} H ${w * .93}`} {...shape} fill="none" /></>;
      break;
    case 'acSource':
    case 'dcSource': {
      const radius = Math.min(w * .4, h * .34);
      graphic = <><path d={`M ${w / 2} 0 V ${h / 2 - radius} M ${w / 2} ${h / 2 + radius} V ${h}`}
        {...shape} fill="none" />
        <circle cx={w / 2} cy={h / 2} r={radius} {...shape} fill="none" />
        {e.kind === 'acSource'
          ? <path d={`M ${w / 2 - radius * .6} ${h / 2} C ${w / 2 - radius * .4} ${h / 2 - radius * .55}
              ${w / 2 - radius * .2} ${h / 2 - radius * .55} ${w / 2} ${h / 2}
              C ${w / 2 + radius * .2} ${h / 2 + radius * .55} ${w / 2 + radius * .4} ${h / 2 + radius * .55}
              ${w / 2 + radius * .6} ${h / 2}`} {...shape} fill="none" />
          : <path d={`M ${w / 2 - radius * .35} ${h / 2 - radius * .38} H ${w / 2 + radius * .35}
              M ${w / 2} ${h / 2 - radius * .7} V ${h / 2 - radius * .06}
              M ${w / 2 - radius * .35} ${h / 2 + radius * .42} H ${w / 2 + radius * .35}`} {...shape} fill="none" />}</>;
      break;
    }
    case 'relay':
      graphic = <><path d={`M ${w / 2} 0 V ${h * .18} M ${w / 2} ${h * .82} V ${h}`}
        {...shape} fill="none" />
        <rect x={w * .14} y={h * .18} width={w * .72} height={h * .64} {...shape} fill="none" />
        <text x={w / 2} y={h * .46} fill={color} textAnchor="middle" dominantBaseline="middle"
          fontSize={Math.min(w, h) * .28} fontFamily="Arial, sans-serif">I&gt;</text>
        <path d={`M ${w * .31} ${h * .67} H ${w * .42} L ${w * .64} ${h * .59} M ${w * .64} ${h * .67} H ${w * .72}`}
          {...shape} fill="none" /></>;
      break;
    case 'terminal': {
      const radius = Math.min(w, h) * .22;
      graphic = <><path d={`M 0 ${h / 2} H ${w / 2 - radius} M ${w / 2 + radius} ${h / 2} H ${w}`}
        {...shape} fill="none" />
        <circle cx={w / 2} cy={h / 2} r={radius} {...shape} fill="none" /></>;
      break;
    }
    case 'transformer':
      graphic = <><path d={`M ${w / 2} 0 V ${h * .14} M ${w / 2} ${h * .86} V ${h}`} {...shape} fill="none" />
        <circle cx={w / 2} cy={h * .37} r={Math.min(w * .36, h * .24)} {...shape} fill="none" />
        <circle cx={w / 2} cy={h * .63} r={Math.min(w * .36, h * .24)} {...shape} fill="none" /></>;
      break;
    case 'ground':
      graphic = <path d={`M ${w / 2} 0 V ${h * .55} M ${w * .1} ${h * .55} H ${w * .9} M ${w * .25} ${h * .72} H ${w * .75} M ${w * .4} ${h * .9} H ${w * .6}`} {...shape} fill="none" />;
      break;
    case 'motor':
    case 'generator':
      graphic = <><circle cx={w / 2} cy={h / 2} r={Math.min(w, h) * .42} {...shape} />
        <text x={w / 2} y={h / 2} fill={color} textAnchor="middle" dominantBaseline="middle" fontSize={Math.min(w, h) * .4}
          fontFamily="Arial, sans-serif">{e.kind === 'motor' ? 'M' : 'G'}</text></>;
      break;
    case 'image':
      graphic = resource ? <image width={w} height={h} preserveAspectRatio="xMidYMid meet" href={`data:${resource.mediaType};base64,${resource.dataBase64}`} />
        : <><rect width={w} height={h} {...shape} /><path d={`M ${w * .2} ${h * .75} L ${w * .43} ${h * .4} L ${w * .62} ${h * .62} L ${w * .78} ${h * .3}`} {...shape} fill="none" /></>;
      break;
    default:
      graphic = null;
  }
  const title = `${e.text || labels[e.kind]}${symbol ? ' · 自绘电气图元 v1' : ''}${e.binding ? ` · ${e.binding.pointId}（${e.binding.nodeId}）` : e.bindingSlot ? ' · 未关联采集点' : ' · 静态图元'}${switchKind && contactState === 'unknown' ? ' · 开合未知' : ''}${state
    ? ` · ${statusLabel(state.status)} · ${qualityLabel(state.quality)}\n源时间：${formatPointTime(state.sourceTime)}\n接收时间：${formatPointTime(state.receivedTime)}` : ''}`;
  return <g transform={`translate(${e.x} ${e.y}) rotate(${e.rotation} ${w / 2} ${h / 2})`}
    data-switch-state={switchKind ? contactState : undefined}>
    {!compact && <title>{title}</title>}
    {gradient && <defs><linearGradient id={gradientId} x1="0%" y1="0%" x2={gradient.x2} y2={gradient.y2}>
      <stop offset="0%" stopColor={gradient.from}/><stop offset="100%" stopColor={gradient.to}/>
    </linearGradient></defs>}
    {badgeLayout && !stationSymbol ? <g transform={`translate(0 ${badgeLayout.header}) scale(${Math.min(badgeLayout.bodyWidth / w, badgeLayout.bodyHeight / h)})`}>{graphic}</g> : graphic}
    {showBadges && <EquipmentBadges element={e} reading={reading} readings={readings} statuses={statuses} />}
    {!compact && !dense && e.binding && !monitoringSymbolMap.has(e.kind) && !['value', 'text', 'bar', 'gauge', 'trend'].includes(e.kind) && <>
      <text x={w / 2} y={h + 18} textAnchor="middle" fill={captionColor} fontSize="12" fontWeight="500">{captionText}</text>
      {state?.status !== 'current' && <text x={w / 2} y={h + 33} textAnchor="middle" fill="#64748b" fontSize="10">{statusLabel(state?.status)}</text>}
    </>}
    {!compact && e.binding && ['value', 'text'].includes(e.kind) && state?.status !== 'current'
      && <circle cx={w - 4} cy={4} r="3" fill="#64748b"><title>{statusLabel(state?.status)}</title></circle>}
    {!compact && e.binding && ['bar', 'gauge', 'trend'].includes(e.kind) && state?.status !== 'current'
      && <text x={w / 2} y={h + 14} textAnchor="middle" fill="#64748b" fontSize="10">{statusLabel(state?.status)}</text>}
  </g>;
}

const MemoElementGraphic = memo(ElementGraphic, (a,b)=>a.element===b.element&&a.reading===b.reading&&a.resource===b.resource&&a.compact===b.compact&&a.dense===b.dense&&a.showTerminals===b.showTerminals&&a.paintId===b.paintId&&(!a.element.statusBindings||Object.values(a.element.statusBindings).every(binding=>a.readings?.[JSON.stringify([binding.nodeId,binding.pointId])]===b.readings?.[JSON.stringify([binding.nodeId,binding.pointId])])));

export function SceneSvg({scene, readings = {}, selection = [], highlightGroupId = '', showGrid = false, onElementPointer,isElementInteractive,
  onElementActivate, onCanvasPointer, onResizePointer, onWirePointPointer, marquee, wirePreview, showTerminals = false, zoom = 1, hideNavigation = false, cadOutlineOnly = false}) {
  const gridId = useId().replaceAll(':', '');
  const detailIds=collectorDetailIds(scene);
  const selected = new Set(selectedElementIds(scene, selection));
  const selectedBounds = selectionBounds(scene, selection);
  const zoomScale = Math.max(.05, zoom);
  const handleSize = 8 / zoomScale;
  const activate = (event, e) => {
    if (onElementActivate) onElementActivate(event, e);
    else if (event.type === 'keydown') onElementPointer?.(event, e);
  };
  const interactive = Boolean(onElementPointer || onElementActivate);
  const canvasHeight = sceneCanvasHeight(scene, hideNavigation);
  return <svg className="sc-scene" role={interactive ? 'group' : 'img'} aria-label={scene.name}
    viewBox={`0 0 ${scene.width} ${canvasHeight}`} width={scene.width * zoom} height={canvasHeight * zoom} onPointerDown={onCanvasPointer}>
    <defs><pattern id={gridId} width={scene.gridSize} height={scene.gridSize} patternUnits="userSpaceOnUse">
      <path d={`M ${scene.gridSize} 0 L 0 0 0 ${scene.gridSize}`} fill="none" stroke="#cbd5e1" strokeWidth=".5" />
      <circle cx="0" cy="0" r=".8" fill="#94a3b8" />
    </pattern></defs>
    <rect width={scene.width} height={scene.height} fill={cadOutlineOnly?'transparent':scene.background} />
    <CadBackgroundSvg background={scene.cadBackground} outlineOnly={cadOutlineOnly}/>
    {showGrid && <rect width={scene.width} height={scene.height} fill={`url(#${gridId})`} />}
    {scene.elements.filter(e => !detailIds.has(e.id) && !(hideNavigation && scene.navigation && e.groupId === scene.navigation.groupId))
      .sort((a, b) => a.layer - b.layer).map(e => {
      const box = elementBounds(e);
      const acceptsInteraction = !isElementInteractive || isElementInteractive(e);
      const actionable = acceptsInteraction && Boolean(onElementPointer || (onElementActivate && (isElementInteractive || e.linkScreenId)));
      return <g key={e.id} data-element-id={e.id} data-element-kind={e.kind} className={selected.has(e.id) || highlightGroupId && e.groupId === highlightGroupId ? 'sc-element sc-element-selected' : 'sc-element'}
        tabIndex={actionable ? 0 : undefined} role={actionable ? 'button' : undefined}
        aria-label={`${labels[e.kind]}${e.text ? ` ${e.text}` : ''}${e.binding ? `，逻辑点 ${e.binding.pointId}` : ''}${e.linkScreenId ? '，打开关联画面' : onElementPointer ? '，选择图元' : ''}`}
        aria-pressed={onResizePointer ? selected.has(e.id) : undefined}
        onPointerDown={event => {if(acceptsInteraction)onElementPointer?.(event, e);}} onClick={event => {if(acceptsInteraction)onElementActivate?.(event, e);}}
        onKeyDown={event => {
          if (actionable && ['Enter', ' '].includes(event.key)) { event.preventDefault(); event.stopPropagation(); activate(event, e); }
        }}>
        {/* Wires use their real bounds; a narrow line remains easy to select at any zoom. */}
        <rect x={box.left - (e.kind === 'wire' ? 4 / zoomScale : 0)} y={box.top - (e.kind === 'wire' ? 4 / zoomScale : 0)}
          width={Math.max(1, box.width) + (e.kind === 'wire' ? 8 / zoomScale : 0)} height={Math.max(1, box.height) + (e.kind === 'wire' ? 8 / zoomScale : 0)} fill="transparent" />
        <MemoElementGraphic dense={!!scene.collector} element={e} paintId={`${gridId}-surface-${e.id}`} readings={readings} reading={readings[JSON.stringify([e.binding?.nodeId, e.binding?.pointId])]}
          resource={scene.resources.find(r => r.id === e.resourceId)} showTerminals={showTerminals} />
      </g>;
    })}
    {selectedBounds && <g className="sc-selection-overlay">
      {scene.elements.filter(e => selected.has(e.id)).map(e => {
        const box = elementBounds(e);
        return <g key={e.id}>
          <rect x={box.left - 3 / zoomScale} y={box.top - 3 / zoomScale} width={Math.max(1, box.width) + 6 / zoomScale}
            height={Math.max(1, box.height) + 6 / zoomScale} fill="none" stroke="#2563eb" strokeWidth="1.3"
            strokeDasharray={e.rotation % 360 ? '4 3' : undefined} vectorEffect="non-scaling-stroke" pointerEvents="none">
            {e.rotation % 360 !== 0 && <title>旋转图元可移动；将旋转角恢复为 0° 后可拖动缩放。</title>}
          </rect>
          {onResizePointer && selected.size === 1 && e.rotation % 360 === 0 && resizeHandles.map(handle => {
            const p = handleLocation(box, handle);
            return <rect key={handle} data-resize-handle={handle} x={p.x - handleSize / 2} y={p.y - handleSize / 2}
              width={handleSize} height={handleSize} rx={1 / zoomScale} fill="#ffffff" stroke="#2563eb" strokeWidth="1.3"
              vectorEffect="non-scaling-stroke" style={{cursor: handleCursor[handle]}}
              onPointerDown={event => { event.stopPropagation(); onResizePointer(event, e, handle); }} />;
          })}
          {onWirePointPointer && selected.size === 1 && e.kind === 'wire' && e.rotation % 360 === 0
            && [0, e.points.length - 1].map(index => <circle key={index} data-wire-endpoint={index}
              cx={e.x + e.points[index].x} cy={e.y + e.points[index].y} r={5 / zoomScale} fill="#2563eb" stroke="#ffffff" strokeWidth="1.5"
              vectorEffect="non-scaling-stroke" style={{cursor: 'crosshair'}}
              onPointerDown={event => { event.stopPropagation(); onWirePointPointer(event, e, index); }}><title>拖动连线端点</title></circle>)}
        </g>;
      })}
      {selected.size > 1 && <rect x={selectedBounds.left - 5 / zoomScale} y={selectedBounds.top - 5 / zoomScale}
        width={Math.max(1, selectedBounds.width) + 10 / zoomScale} height={Math.max(1, selectedBounds.height) + 10 / zoomScale}
        fill="none" stroke="#2563eb" strokeWidth="1" strokeDasharray="5 4" vectorEffect="non-scaling-stroke" pointerEvents="none" />}
    </g>}
    {marquee && <rect x={Math.min(marquee.x, marquee.x + marquee.width)} y={Math.min(marquee.y, marquee.y + marquee.height)}
      width={Math.abs(marquee.width)} height={Math.abs(marquee.height)} fill="#2563eb" fillOpacity=".08" stroke="#2563eb"
      strokeWidth="1" strokeDasharray="4 3" vectorEffect="non-scaling-stroke" pointerEvents="none" />}
    {wirePreview?.start && wirePreview?.end && <g pointerEvents="none">
      <polyline points={`${wirePreview.start.x},${wirePreview.start.y} ${wirePreview.end.x},${wirePreview.start.y} ${wirePreview.end.x},${wirePreview.end.y}`}
        fill="none" stroke="#2563eb" strokeWidth="2" strokeDasharray="6 4" strokeLinecap="round" vectorEffect="non-scaling-stroke" />
      <circle cx={wirePreview.start.x} cy={wirePreview.start.y} r={4 / zoomScale} fill="#2563eb" />
      <circle cx={wirePreview.end.x} cy={wirePreview.end.y} r={4 / zoomScale} fill="#ffffff" stroke="#2563eb" strokeWidth="1.5" vectorEffect="non-scaling-stroke" />
    </g>}
  </svg>;
}
