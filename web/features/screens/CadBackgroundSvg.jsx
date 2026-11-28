import React from 'react';
import {cadToScene} from './cad-background.mjs';
export function CadBackgroundSvg({background,outlineOnly=false}) {
  if(!background)return null;
  const {plan,transform:t}=background;
  const schematic=plan.layers.some(layer=>layer.name==='pdf:schematic-v2'),compact=plan.layers.some(layer=>layer.name==='pdf:compact-v1');
  const source=plan.layers.some(layer=>layer.name==='pdf:source-v3');
  const points=values=>values.map(p=>{const v=cadToScene(p,t);return `${v.x},${v.y}`;}).join(' ');
  const lineColor=outlineOnly?'var(--cad-outline-line, #526b87)':'#94a3b8';
  const labelColor=outlineOnly?'var(--cad-outline-label, #617487)':'#617487';
  return <g className="sc-cad-background" aria-label={`CAD 底图 ${background.sourceName}`} pointerEvents="none" fill="none" stroke={lineColor} strokeWidth="1" vectorEffect="non-scaling-stroke">
    {schematic&&!outlineOnly&&plan.polygons.map((p,n)=><polygon key={`fill${n}`} points={points(p.points)} fill="#f8fafc" stroke="none"/>)}
    {plan.segments.map((segment,index)=>{
      const a=cadToScene(segment.a,t),b=cadToScene(segment.b,t);
      const wall=segment.layer==='pdf:wall',door=segment.layer==='pdf:door',window=segment.layer==='pdf:window';
      const stroke=outlineOnly?undefined:wall?(source?'#526b87':'#a8b8c9'):door?'#a0b4c8':window?'#60a5c7':undefined;
      const width=outlineOnly?(wall?1.4:1):wall?(source?1.8:compact?2:schematic?5:3.5):door?1.2:window?1.5:undefined;
      return <line key={`s${index}`} x1={a.x} y1={a.y} x2={b.x} y2={b.y} stroke={stroke} strokeWidth={width}
        strokeLinecap={wall?'square':undefined} vectorEffect={outlineOnly||wall&&compact?'non-scaling-stroke':undefined}/>;
    })}
    {!schematic&&plan.polygons.map((p,n)=><polygon key={`p${n}`} points={points(p.points)} fill={outlineOnly?'none':'#f1f5f9'} fillOpacity={outlineOnly?undefined:.35}/>)}
    {plan.texts.map((v,n)=>{const p=cadToScene([v.x,v.y],t),room=v.layer==='pdf:room',original=v.text.split('\n'),lines=[...original];
      if(compact)for(let i=0;i+1<lines.length;i++)if(/^\d{1,2}$/.test(lines[i])&&/^[a-zA-Z]$/.test(lines[i+1]))lines.splice(i,2,lines[i]+lines[i+1]);
      const y=p.y+(compact?(original.length-lines.length)*10:0);
      return <text key={`t${n}`} x={p.x} y={y} stroke="none" fill={labelColor} fontSize={source?12:compact?14:schematic?18:room?20:24} fontWeight={schematic?600:undefined} fontFamily={schematic||source?"'Noto Sans SC','Microsoft YaHei',sans-serif":undefined} textAnchor={room?'middle':undefined}>{lines.map((line,i)=><tspan key={i} x={p.x} dy={i?(compact?20:22):0}>{line}</tspan>)}</text>;})}
  </g>;
}
