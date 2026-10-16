import React from 'react';
import {cadToScene} from './cad-background.mjs';
export function CadBackgroundSvg({background}) {
  if(!background)return null;
  const {plan,transform:t}=background;
  const points=values=>values.map(p=>{const v=cadToScene(p,t);return `${v.x},${v.y}`;}).join(' ');
  return <g className="sc-cad-background" aria-label={`CAD 底图 ${background.sourceName}`} pointerEvents="none" fill="none" stroke="#94a3b8" strokeWidth="1" vectorEffect="non-scaling-stroke">
    {plan.segments.map((s,n)=>{const a=cadToScene(s.a,t),b=cadToScene(s.b,t);return <line key={`s${n}`} x1={a.x} y1={a.y} x2={b.x} y2={b.y}/>;})}
    {plan.polygons.map((p,n)=><polygon key={`p${n}`} points={points(p.points)} fill="#f1f5f9" fillOpacity=".35"/>)}
    {plan.texts.map((v,n)=>{const p=cadToScene([v.x,v.y],t);return <text key={`t${n}`} x={p.x} y={p.y} stroke="none" fill="#64748b" fontSize="24">{v.text}</text>;})}
  </g>;
}
