import React from 'react';
const vector = {vectorEffect: 'non-scaling-stroke', strokeLinejoin: 'round', strokeLinecap: 'round'};
export function IsoBox({x, y, width: w, height: h, depth: d = 20, palette: p, front, side, top}) {
  const edge = {stroke: p.line, strokeWidth: p.lineWidth ?? 1.2, ...vector};
  return <g data-iso-primitive="box" data-iso-material={p.materialRole}>
    <path d={`M ${x} ${y} L ${x + d} ${y - d / 2} H ${x + w + d} L ${x + w} ${y} Z`} fill={top ?? p.top} {...edge} />
    <path d={`M ${x + w} ${y} L ${x + w + d} ${y - d / 2} V ${y + h - d / 2} L ${x + w} ${y + h} Z`} fill={side ?? p.side} {...edge} />
    <rect x={x} y={y} width={w} height={h} rx={1.2} fill={front ?? p.front} {...edge} />
  </g>;
}
export function IsoCylinder({cx, cy, width: w, height: h, palette: p, fill}) {
  const r = w / 2, ry = Math.max(2, w * .18), edge = {stroke: p.line, strokeWidth: p.lineWidth ?? 1.2, ...vector};
  return <g data-iso-primitive="cylinder" data-iso-material={p.materialRole}>
    <path d={`M ${cx - r} ${cy} V ${cy + h} C ${cx - r} ${cy + h + ry} ${cx + r} ${cy + h + ry} ${cx + r} ${cy + h} V ${cy} Z`} fill={fill ?? p.front} {...edge} />
    <path d={`M ${cx + r * .62} ${cy + ry * .5} V ${cy + h - ry * .3}`} fill="none" stroke={p.side} strokeWidth={Math.max(2, w * .13)} {...vector} />
    <ellipse cx={cx} cy={cy} rx={r} ry={ry} fill={p.top} {...edge} />
    <path d={`M ${cx - r} ${cy + h} C ${cx - r} ${cy + h + ry} ${cx + r} ${cy + h + ry} ${cx + r} ${cy + h}`} fill="none" {...edge} />
  </g>;
}
export function Bushing({x, y, height: h = 60, width: w = 16, ribs = 7, palette: p}) {
  const r = w / 2, edge = {stroke: p.insulatorDark, strokeWidth: .8, ...vector};
  return <g data-iso-primitive="bushing" data-iso-material="porcelain">
    <rect x={x - w * .22} y={y + 3} width={w * .44} height={h - 6} fill={p.insulatorDark} />
    {Array.from({length: ribs}, (_, i) => <ellipse key={i} cx={x} cy={y + 9 + i * (h - 18) / Math.max(1, ribs - 1)} rx={r} ry={w * .2} fill={p.insulator} {...edge} />)}
    <rect x={x - w * .26} y={y} width={w * .52} height={5} rx={1} fill={p.dark} />
    <ellipse cx={x} cy={y + h - 2} rx={w * .45} ry={w * .16} fill={p.side} stroke={p.line} strokeWidth={1} {...vector} />
  </g>;
}
export function GroundShadow({cx = 120, cy = 184, rx = 92, ry = 7}) {
  return <ellipse data-iso-primitive="shadow" cx={cx} cy={cy} rx={rx} ry={ry} fill="#153451" opacity=".065" />;
}
export function Vent({x, y, width, rows = 4, spacing = 5, palette: p}) {
  return <g data-iso-primitive="vent" stroke={p.dark} strokeWidth={1.2} opacity=".5" {...vector}>
    {Array.from({length: rows}, (_, i) => <path key={i} d={`M ${x} ${y + i * spacing} H ${x + width}`} />)}
  </g>;
}
export function Plate({x, y, width, height, text, palette: p}) {
  return <g data-iso-primitive="plate">
    <rect x={x} y={y} width={width} height={height} rx={2} fill={p.dark} opacity=".86" />
    {text && <text x={x + width / 2} y={y + height / 2} textAnchor="middle" dominantBaseline="middle" fill="#ffffff"
      fontSize={Math.min(9, height * .68, width / Math.max(1, String(text).length) * 1.2)} fontWeight="600">{text}</text>}
  </g>;
}
