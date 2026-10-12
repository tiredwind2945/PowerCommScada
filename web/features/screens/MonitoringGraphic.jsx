import React from 'react';
import {monitoringSymbolMap, monitoringRangeKinds} from './monitoring-catalog.mjs';
import {flowDirection, monitoringArc, monitoringBand, monitoringNumeric, monitoringRatio, monitoringText} from './monitoring-values.mjs';
import {statusLabel} from './presentation.mjs';
import {monitoringTerminalPositions} from './drawicon-geometry.mjs';
import './monitoring.css';

const unknown = '#64748b', warning = '#d97706', danger = '#dc2626';
const tagKinds = ['tagMaintenance', 'tagGrounded', 'tagBlocked', 'tagLocal', 'tagRemote', 'tagWarning'];
function Text({children, x, y, width, size = 14, color, anchor = 'middle', weight = 500}) {
  const label = String(children ?? ''), units = [...label].reduce((sum, char) => sum + (char.charCodeAt(0) > 255 ? 1 : .62), 0);
  return <text x={x} y={y} textAnchor={anchor} dominantBaseline="middle" fill={color}
    fontSize={Math.min(size, width / Math.max(1, units))} fontWeight={weight}
    style={{fontVariantNumeric: 'tabular-nums'}}><title>{label}</title>{label}</text>;
}
function TagIcon({kind, paint, color}) {
  if (kind === 'tagMaintenance') return <><path d="M 23 14 L 30 21 L 40 18 C 45 27 42 35 33 37 L 20 53 L 12 46 L 25 31 C 17 26 17 19 23 14 Z" {...paint} />
    <circle cx={16} cy={47} r={2} fill={color} /></>;
  if (kind === 'tagGrounded') return <path d="M 27 12 V 34 M 12 34 H 42 M 17 42 H 37 M 22 50 H 32" {...paint} />;
  if (kind === 'tagBlocked') return <><path d="M 18 29 V 23 A 9 9 0 0 1 36 23 V 29" {...paint} />
    <rect x={13} y={29} width={28} height={23} rx={4} {...paint} /><path d="M 27 36 V 44" {...paint} /></>;
  if (kind === 'tagLocal') return <><circle cx={27} cy={31} r={17} {...paint} />
    <circle cx={27} cy={31} r={9} {...paint} /><path d="M 27 17 V 31 L 35 36 M 19 53 H 35" {...paint} /></>;
  if (kind === 'tagRemote') return <><path d="M 10 21 Q 27 7 44 21 M 16 28 Q 27 17 38 28 M 21 35 Q 27 29 33 35" {...paint} />
    <circle cx={27} cy={41} r={3} fill={color} /><path d="M 27 46 V 55 M 20 55 H 34" {...paint} /></>;
  return <><path d="M 27 12 L 46 49 H 8 Z" {...paint} /><path d="M 27 25 V 36" {...paint} />
    <circle cx={27} cy={42} r={1.7} fill={color} /></>;
}
function Bands({e, x, y, width, height}) {
  if (!e.zones || !e.range) return null;
  const ratio = n => (n - e.range.minimum) / (e.range.maximum - e.range.minimum);
  const warn = ratio(e.zones.warning), critical = ratio(e.zones.danger);
  return <g data-monitoring-zones="true" opacity=".25">
    <rect x={x} y={y + (1 - warn) * height} width={width} height={warn * height} fill="#16a34a" />
    <rect x={x} y={y + (1 - critical) * height} width={width} height={(critical - warn) * height} fill={warning} />
    <rect x={x} y={y} width={width} height={(1 - critical) * height} fill={danger} />
  </g>;
}

export function MonitoringGraphic({element: e, reading, state, color = e.stroke, compact = false, showTerminals = false}) {
  if (!monitoringSymbolMap.has(e.kind)) return null;
  // Never inspect an ambient reading for an unbound element or a palette icon.
  const observed = !compact && e.binding ? reading : undefined;
  const text = monitoringText(e, observed, compact), numeric = monitoringNumeric(e, observed, compact);
  const ratio = monitoringRatio(e, observed, compact), band = monitoringBand(e, observed, compact);
  const valueColor = numeric === null && e.binding ? unknown : band === 'danger' ? danger : band === 'warning' ? warning : color;
  const paint = {stroke: color, strokeWidth: e.strokeWidth, fill: 'none', strokeLinecap: 'round', strokeLinejoin: 'round', vectorEffect: 'non-scaling-stroke'};
  const content = (label, x, y, width, size = 14, ink = color, anchor = 'middle') =>
    <Text x={x} y={y} width={width} size={size} color={ink} anchor={anchor}>{label}</Text>;
  const status = !compact && e.binding ? state?.status !== 'current' ? statusLabel(state?.status)
    : monitoringRangeKinds.includes(e.kind) && numeric === null ? '数值不可用于绘图' : '' : '';
  const footer = (width, height) => status && content(status, width / 2, height - 10, width - 20, 10, unknown);
  const terminals = !compact && showTerminals ? monitoringTerminalPositions({...e, x: 0, y: 0, rotation: 0}) : [];
  let graphic, vw = 240, vh = 160, direction;
  if (['arrowLine', 'flowLine'].includes(e.kind)) {
    vh = 64;
    const flow = e.kind === 'arrowLine' ? {direction: 'forward', animated: false} : flowDirection(e, observed, compact);
    direction = flow.direction;
    const lineColor = direction === 'unknown' ? unknown : color;
    const flowPaint = {...paint, stroke: lineColor};
    const chevrons = [60, 120, 180].map(x => <path key={x} d={direction === 'reverse' ? `M ${x + 8} 25 L ${x} 32 L ${x + 8} 39`
      : `M ${x - 8} 25 L ${x} 32 L ${x - 8} 39`} {...flowPaint} strokeWidth={Math.max(1, e.strokeWidth)} />);
    const forwardClass = flow.animated ? 'sc-monitoring-flow-active' : undefined;
    graphic = <>
      {e.kind === 'flowLine' && <path d="M 0 32 H 240" stroke={lineColor} strokeOpacity=".17" strokeWidth={Math.max(4, e.strokeWidth * 3)} fill="none" />}
      <path d="M 0 32 H 240" {...flowPaint} strokeDasharray={e.kind === 'flowLine' ? '8 12' : undefined}
        className={forwardClass && `${forwardClass}${direction === 'reverse' ? ' sc-monitoring-flow-reverse' : ''}`} data-flow-animation={flow.animated ? 'active' : 'stopped'} />
      {direction === 'both' ? <><path d="M 8 25 L 0 32 L 8 39 M 232 25 L 240 32 L 232 39" {...flowPaint} />
        {flow.animated && <path d="M 0 32 H 240" {...flowPaint} strokeOpacity=".5" strokeDasharray="8 12"
          className="sc-monitoring-flow-active sc-monitoring-flow-reverse" />}</>
        : ['forward', 'reverse'].includes(direction) ? e.kind === 'arrowLine'
          ? <path d="M 226 21 L 240 32 L 226 43" {...flowPaint} /> : chevrons : null}
      {direction === 'unknown' && content('方向未知', 120, 14, 180, 11, unknown)}
      {direction === 'zero' && content('零流量', 120, 14, 180, 11, color)}
      {!compact && (e.binding || e.text) && content(text, 120, 53, 220, 12, lineColor)}
    </>;
  } else if (tagKinds.includes(e.kind)) {
    vw = 220; vh = 84;
    graphic = <>
      <path d="M 20 11 H 205 Q 214 11 214 20 V 65 Q 214 74 205 74 H 20 L 6 60 V 25 Z" {...paint} fill={e.fill} />
      <circle cx={14} cy={42} r={3} {...paint} />
      <g transform="translate(22 9)"><TagIcon kind={e.kind} paint={paint} color={color} /></g>
      {content(monitoringSymbolMap.get(e.kind).label, 139, 27, 120, 10, color)}
      {content(text, 139, 48, 120, 23, color)}
      {!compact && e.binding && state?.status !== 'current' && content(status, 139, 64, 120, 8, unknown)}
    </>;
  } else if (e.kind === 'thermometer') {
    vw = 140; vh = 260;
    graphic = <>
      {content(text, 70, 17, 126, 18, valueColor)}
      <rect x={40} y={36} width={28} height={157} rx={14} {...paint} fill={e.fill === 'none' ? 'none' : '#f8fafc'} />
      <Bands e={e} x={46} y={44} width={16} height={146} />
      <circle cx={54} cy={208} r={24} {...paint} fill={e.fill === 'none' ? 'none' : '#f8fafc'} />
      {ratio !== null && <g data-monitoring-value="thermometer"><rect x={48} y={190 - ratio * 146} width={12} height={ratio * 146 + 18}
        rx={5} fill={valueColor} /><circle cx={54} cy={208} r={17} fill={valueColor} /></g>}
      {[0, .25, .5, .75, 1].map(t => <g key={t}><path d={`M 74 ${190 - t * 146} H 82`} {...paint} />
        {content(e.range.minimum + (e.range.maximum - e.range.minimum) * t, 88, 190 - t * 146, 46, 10, color, 'start')}</g>)}
      {ratio === null && content('—', 54, 208, 36, 24, unknown)}
      {footer(vw, vh)}
    </>;
  } else if (e.kind === 'liquidLevel') {
    vw = 200; vh = 240;
    graphic = <>
      {content(text, 100, 17, 180, 20, valueColor)}
      <path d="M 22 37 V 187 Q 22 199 34 199 H 128 Q 140 199 140 187 V 37" {...paint} fill={e.fill === 'none' ? 'none' : '#f8fafc'} />
      <Bands e={e} x={30} y={43} width={102} height={148} />
      {ratio !== null && <g data-monitoring-value="liquidLevel"><rect x={30} y={191 - ratio * 148} width={102} height={ratio * 148} fill={valueColor} opacity=".78" />
        <path d={`M 30 ${191 - ratio * 148} H 132`} stroke={valueColor} strokeWidth={2} fill="none" /></g>}
      <path d="M 15 37 H 147 M 18 203 H 144" {...paint} />
      {[0, .25, .5, .75, 1].map(t => <g key={t}><path d={`M 145 ${191 - t * 148} H 151`} {...paint} />
        {content(e.range.minimum + (e.range.maximum - e.range.minimum) * t, 156, 191 - t * 148, 38, 10, color, 'start')}</g>)}
      {ratio === null && content('等待有效数值', 81, 121, 100, 11, unknown)}
      {footer(vw, vh)}
    </>;
  } else if (e.kind === 'dialGauge') {
    vw = 240; vh = 230;
    const arc = (from, to) => monitoringArc(120, 110, 88, 88, 135 + from * 270, (to - from) * 270);
    const angle = (135 + (ratio ?? 0) * 270) * Math.PI / 180;
    const warningRatio = e.zones ? (e.zones.warning - e.range.minimum) / (e.range.maximum - e.range.minimum) : 1;
    const dangerRatio = e.zones ? (e.zones.danger - e.range.minimum) / (e.range.maximum - e.range.minimum) : 1;
    graphic = <>
      <circle cx={120} cy={110} r={96} {...paint} fill={e.fill === 'none' ? 'none' : '#f8fafc'} />
      <path d={arc(0, 1)} stroke="#dbe3ee" strokeWidth={9} fill="none" />
      {e.zones && <g data-monitoring-zones="true"><path d={arc(0, warningRatio)} stroke="#16a34a" strokeWidth={7} fill="none" opacity=".7" />
        <path d={arc(warningRatio, dangerRatio)} stroke={warning} strokeWidth={7} fill="none" opacity=".7" />
        <path d={arc(dangerRatio, 1)} stroke={danger} strokeWidth={7} fill="none" opacity=".7" /></g>}
      {Array.from({length: 11}, (_, index) => {
        const a = (135 + index * 27) * Math.PI / 180, major = index % 2 === 0;
        return <g key={index}><path d={`M ${120 + 80 * Math.cos(a)} ${110 + 80 * Math.sin(a)} L ${120 + (major ? 69 : 74) * Math.cos(a)} ${110 + (major ? 69 : 74) * Math.sin(a)}`} {...paint} />
          {major && content(e.range.minimum + (e.range.maximum - e.range.minimum) * index / 10,
            120 + 57 * Math.cos(a), 110 + 57 * Math.sin(a), 32, 9, color)}</g>;
      })}
      {ratio !== null && <g data-monitoring-value="dialGauge"><path d={`M ${120 - 9 * Math.cos(angle)} ${110 - 9 * Math.sin(angle)} L ${120 + 58 * Math.cos(angle)} ${110 + 58 * Math.sin(angle)}`}
        stroke={valueColor} strokeWidth={3} fill="none" /><circle cx={120} cy={110} r={5} fill={valueColor} /></g>}
      {ratio === null && content('—', 120, 106, 40, 24, unknown)}
      {content(text, 120, 150, 116, 18, valueColor)}
      {footer(vw, vh)}
    </>;
  } else if (e.kind === 'comparisonColumn') {
    vw = 120; vh = 240;
    graphic = <>
      {content(text, 60, 17, 104, 16, valueColor)}
      <rect x={42} y={42} width={62} height={148} rx={4} fill="#e9eef5" />
      {[0, .25, .5, .75, 1].map(t => <g key={t}><path d={`M 36 ${190 - t * 148} H 107`} stroke="#dbe3ee" strokeWidth={1} fill="none" />
        {content(e.range.minimum + (e.range.maximum - e.range.minimum) * t, 31, 190 - t * 148, 29, 9, color, 'end')}</g>)}
      {ratio !== null && <rect data-monitoring-value="comparisonColumn" x={45} y={190 - ratio * 148} width={56} height={ratio * 148} rx={3} fill={valueColor} />}
      <path d="M 36 35 V 196 H 111" {...paint} />
      {ratio === null && content('—', 73, 112, 36, 22, unknown)}
      {footer(vw, vh)}
    </>;
  } else if (e.kind === 'feederLine') {
    vw = 120; vh = 240;
    graphic = <><path d="M 60 0 V 103 M 60 137 V 240 M 60 56 H 91 M 91 47 V 65" {...paint} />
      <circle cx={60} cy={30} r={5} {...paint} fill={e.fill} /><circle cx={60} cy={210} r={5} {...paint} fill={e.fill} />
      <rect x={31} y={103} width={58} height={34} rx={5} {...paint} fill={e.fill} />
      {content(text, 60, 120, 50, 14)}
      {footer(vw, vh)}</>;
  } else if (e.kind === 'tieLine') {
    vh = 140;
    graphic = <><path d="M 0 70 H 240 M 120 70 V 140" {...paint} />
      <circle cx={120} cy={70} r={4} fill={color} /><circle cx={24} cy={70} r={5} {...paint} fill={e.fill} />
      <circle cx={216} cy={70} r={5} {...paint} fill={e.fill} /><circle cx={120} cy={119} r={5} {...paint} fill={e.fill} />
      {content(text, 120, 37, 200, 17)}{footer(vw, vh)}</>;
  } else if (['stationNode', 'deviceNode', 'bayNode'].includes(e.kind)) {
    vw = 240; vh = 150;
    const border = e.kind === 'stationNode' ? 'M 18 34 L 36 15 H 205 L 222 34 V 125 H 18 Z'
      : e.kind === 'deviceNode' ? 'M 27 25 H 213 V 125 H 27 Z'
        : 'M 17 25 H 223 V 125 H 17 Z';
    const left = e.kind === 'stationNode' ? 18 : e.kind === 'deviceNode' ? 27 : 17;
    const right = 240 - left, top = e.kind === 'stationNode' ? 15 : 25;
    graphic = <>
      <path d={`M 120 0 V ${top} M 0 75 H ${left} M ${right} 75 H 240 M 120 125 V 150`} {...paint} />
      <path d={border} {...paint} fill={e.fill} />
      {e.kind === 'stationNode' ? <><path d="M 34 44 H 70 M 34 36 V 54 M 70 36 V 54 M 52 44 V 64" {...paint} />
        <circle cx={52} cy={71} r={9} {...paint} /><circle cx={52} cy={83} r={9} {...paint} /></>
        : e.kind === 'deviceNode' ? <><rect x={42} y={40} width={30} height={40} rx={3} {...paint} />
          <path d="M 47 48 H 67 M 47 54 H 67 M 47 68 H 52 M 58 68 H 63 M 39 87 H 76" {...paint} /></>
          : <><path d="M 34 44 H 83 M 44 44 V 87 M 72 44 V 87" {...paint} />
            <rect x={38} y={57} width={12} height={17} {...paint} /><circle cx={72} cy={69} r={8} {...paint} /></>}
      {content(!compact && e.binding ? e.text || monitoringSymbolMap.get(e.kind).label : text, 149, 55, 121, 17)}
      {!compact && e.binding && content(text, 149, 81, 120, 14)}
      {!compact && e.linkScreenId && content('进入画面 ›', 150, 104, 120, 9)}
      {!compact && e.binding && state?.status !== 'current' && content(status, 149, 105, 120, 9, unknown)}
    </>;
  } else {
    // Shapes retain the exact local geometry chosen in the bounded scene data.
    vw = e.width; vh = e.height;
    const fillPaint = {...paint, fill: e.fill};
    graphic = e.kind === 'polygon' ? <polygon points={(e.points || []).map(p => `${p.x},${p.y}`).join(' ')} {...fillPaint} />
      : e.kind === 'arc' ? <path d={monitoringArc(vw / 2, vh / 2, vw / 2, vh / 2, e.arc.startAngle, e.arc.spanAngle)} {...paint} />
        : <rect width={vw} height={vh} rx={Math.min(vw, vh) * e.cornerRadius / 100} {...fillPaint} />;
    graphic = <>{graphic}{!compact && (e.text || e.binding) && content(text, vw / 2, vh / 2, vw * .8, Math.min(20, vh * .2))}
      {status && content(status, vw / 2, vh * .85, vw * .8, Math.min(10, vh * .12), unknown)}</>;
  }
  return <g data-monitoring-kind={e.kind} data-monitoring-version="1" data-monitoring-status={!e.binding || compact ? 'static' : state?.status || 'unknown'}
    data-monitoring-ratio={monitoringRangeKinds.includes(e.kind) ? ratio ?? 'unknown' : undefined}
    data-monitoring-band={monitoringRangeKinds.includes(e.kind) ? band : undefined} data-flow-direction={direction}>
    <g transform={`scale(${e.width / vw} ${e.height / vh})`}>{graphic}</g>
    {terminals.length > 0 && <g pointerEvents="none" aria-hidden="true">
      {terminals.map(({x, y, number}) => <g key={number} data-terminal-number={number}>
        <circle cx={x} cy={y} r={Math.min(3, e.width * .06, e.height * .06)} stroke="#1768e8" fill="#ffffff" strokeWidth="1.2" />
        <Text x={x + (x < e.width * .75 ? 4 : -4)} y={Math.max(4, Math.min(e.height - 4, y - 6))}
          size={Math.min(8, e.width * .15, e.height * .15)} width={Math.min(12, e.width / 4)} color="#1768e8" anchor={x < e.width * .75 ? 'start' : 'end'}>{number}</Text>
      </g>)}
    </g>}
  </g>;
}
