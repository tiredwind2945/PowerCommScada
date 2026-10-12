import React from 'react';

// The catalogue is compiled into the application. Scene payloads only select a
// known kind: no scene may supply primitive paths, executable SVG or XML.
function Primitive({primitive: p, color, strokeWidth}) {
  const paint = {stroke: color, strokeWidth, fill: p.fill === 'currentColor' ? color : 'none',
    strokeLinecap: 'round', strokeLinejoin: 'round', vectorEffect: 'non-scaling-stroke',
    strokeDasharray: p.dash?.join(' '), 'data-position': p.position};
  switch (p.type) {
    case 'path':
      return <path d={p.d} {...paint} />;
    case 'polyline':
      return <polyline points={p.points.map(point => `${point.x},${point.y}`).join(' ')} {...paint} />;
    case 'polygon':
      return <polygon points={p.points.map(point => `${point.x},${point.y}`).join(' ')} {...paint} />;
    case 'circle':
      return <circle cx={p.cx} cy={p.cy} r={p.r} {...paint} />;
    case 'rect':
      return <rect x={p.x} y={p.y} width={p.width} height={p.height} rx={p.rx} {...paint} />;
    default:
      return null;
  }
}

export function DrawiconGraphic({symbol, element, color, showTerminals = false, compact = false,
  contactState = 'static'}) {
  if (!symbol || symbol.origin !== 'redrawn') return null;
  const box = symbol.viewBox;
  const isSwitch = symbol.category === 'switches';
  const position = contactState === 'static' ? 'open' : contactState;
  const unknown = isSwitch && !['open', 'closed'].includes(position);
  const paint = unknown ? '#64748b' : color || element.stroke || '#475569';
  const lineWidth = element.strokeWidth ?? 2;
  return <g data-drawicon-kind={symbol.kind} data-drawicon-origin="redrawn"
    data-contact-position={isSwitch ? position : undefined}
    transform={`scale(${element.width / box.width} ${element.height / box.height}) translate(${-box.x} ${-box.y})`}>
    {symbol.primitives.filter(p => !p.position || (!unknown && p.position === position)).map((primitive, index) =>
      <Primitive key={index} primitive={primitive} color={paint} strokeWidth={lineWidth} />)}
    {unknown && <text x="50" y="50" textAnchor="middle" dominantBaseline="middle" fontSize="24"
      fill="#64748b" fontWeight="600">?</text>}
    {!compact && showTerminals && <g pointerEvents="none" aria-hidden="true">
      {symbol.terminals.filter(term => !term.center).map(term => <g key={term.number} data-terminal-number={term.number}>
        <circle cx={term.x} cy={term.y} r="3" stroke="#1768e8" fill="#ffffff" strokeWidth="1.2"
          vectorEffect="non-scaling-stroke" />
        <text x={term.x < 75 ? term.x + 5 : term.x - 5} y={Math.max(7, Math.min(94, term.y - 5))}
          fontSize="8" fill="#1768e8" textAnchor={term.x < 75 ? 'start' : 'end'}>{term.number}</text>
      </g>)}
    </g>}
  </g>;
}
