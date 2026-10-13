import React from 'react';
import {resolveFireStyle} from './fire-style.mjs';

// Quiet, flat device illustrations. Housing colours identify the equipment;
// the shared state renderer supplies actual alarm and quality indications.
export function FireDevices({kind, p = {}, element = {}, state}) {
  const c = resolveFireStyle({kind, p, element, state});
  if (!c) return null;
  const strokeWidth = p.line?.strokeWidth ?? 2;
  const outline = {stroke: c.edge, strokeWidth: Math.max(.6, strokeWidth * .7), strokeLinecap: 'round', strokeLinejoin: 'round', vectorEffect: 'non-scaling-stroke'};
  const detail = {...outline, strokeWidth: Math.max(.5, strokeWidth * .45)};
  const shadow = <ellipse cx={60} cy={99} rx={28} ry={3} fill={c.dark} opacity={.055}/>;

  switch (kind) {
    case 'scSmokeDetector': return <g data-fire-device="smoke">
      {shadow}
      <circle cx={60} cy={52} r={38} fill={c.base} {...outline}/>
      <circle cx={60} cy={52} r={29} fill={c.highlight} stroke={c.shade} strokeWidth={1.2}/>
      <rect x={38} y={38} width={44} height={22} rx={11} fill={c.shade}/>
      {[46,55,64,73].map(x => <rect key={x} x={x} y={43} width={4} height={12} rx={2} fill={c.accent}/>)}
      <circle cx={60} cy={72} r={2.5} fill={c.lens}/>
    </g>;
    case 'scHeatDetector': return <g data-fire-device="heat">
      {shadow}
      <circle cx={60} cy={52} r={36} fill={c.base} {...outline}/>
      <circle cx={60} cy={52} r={23} fill={c.shade}/>
      <circle cx={60} cy={52} r={15} fill={c.accent}/>
      <rect x={56} y={43} width={8} height={18} rx={4} fill={c.base}/>
      <path d="M 60 23 V 27 M 85 52 H 89 M 60 77 V 81 M 31 52 H 35" fill="none" stroke={c.lens} strokeWidth={2.5} strokeLinecap="round"/>
    </g>;
    case 'scFlameDetector': return <g data-fire-device="flame">
      {shadow}
      <path d="M 60 68 V 86" fill="none" stroke={c.edge} strokeWidth={7} strokeLinecap="round"/>
      <rect x={42} y={85} width={36} height={7} rx={3.5} fill={c.shade} {...detail}/>
      <rect x={24} y={23} width={72} height={48} rx={17} fill={c.base} {...outline}/>
      <circle cx={48} cy={47} r={19} fill={c.accent}/>
      <circle cx={48} cy={47} r={14} fill={c.dark}/>
      <circle cx={48} cy={47} r={7} fill={c.lens}/>
      <rect x={76} y={37} width={7} height={20} rx={3.5} fill={c.shade}/>
    </g>;
    case 'scAspiratingDetector': return <g data-fire-device="aspirating">
      <path d="M 19 19 H 102 M 19 19 V 52 Q 19 59 26 59 H 38" fill="none" stroke={c.accent} strokeWidth={3.5} strokeLinecap="round"/>
      {[42,64,86].map(x => <circle key={x} cx={x} cy={19} r={1.6} fill={c.dark}/>)}
      <rect x={37} y={34} width={62} height={61} rx={13} fill={c.base} {...outline}/>
      <rect x={37} y={48} width={5} height={27} rx={2.5} fill={c.accent}/>
      <rect x={51} y={46} width={35} height={18} rx={5} fill={c.dark}/>
      <path d="M 58 52 H 74 M 58 58 H 80" fill="none" stroke={c.screen} strokeWidth={2} strokeLinecap="round"/>
      <rect x={52} y={76} width={12} height={4} rx={2} fill={c.shade}/>
      <rect x={69} y={76} width={7} height={4} rx={2} fill={c.shade}/>
      <circle cx={84} cy={78} r={2.5} fill={c.lens}/>
    </g>;
    case 'scManualCallPoint': return <g data-fire-device="call-point">
      {shadow}
      <rect x={25} y={17} width={70} height={77} rx={16} fill={c.base} {...outline}/>
      <rect x={38} y={35} width={44} height={37} rx={8} fill={c.glass}/>
      <circle cx={60} cy={53.5} r={8} fill="none" stroke={c.accent} strokeWidth={2}/>
      <circle cx={60} cy={53.5} r={2.5} fill={c.accent}/>
      <rect x={49} y={82} width={22} height={3} rx={1.5} fill={c.highlight} opacity={.7}/>
    </g>;
    case 'scSounderBeacon': return <g data-fire-device="sounder-beacon">
      {shadow}
      <rect x={33} y={19} width={54} height={75} rx={18} fill={c.base} {...outline}/>
      <path d="M 51 19 H 69 Q 87 19 87 37 V 44 H 33 V 37 Q 33 19 51 19 Z" fill={c.accent}/>
      {[58,67,76].map(y => <rect key={y} x={45} y={y} width={30} height={4} rx={2} fill={c.dark}/>)}
      <circle cx={60} cy={86} r={2} fill={c.lens}/>
    </g>;
    case 'scFirePanel': return <g data-fire-device="fire-panel">
      {shadow}
      <rect x={22} y={16} width={76} height={80} rx={13} fill={c.base} {...outline}/>
      <rect x={33} y={25} width={18} height={3} rx={1.5} fill={c.accent}/>
      <rect x={32} y={37} width={56} height={29} rx={7} fill={c.dark}/>
      <path d="M 40 46 H 61 M 40 54 H 54" fill="none" stroke={c.screen} strokeWidth={2.5} strokeLinecap="round"/>
      <circle cx={77} cy={51.5} r={4} fill={c.lens}/>
      <rect x={34} y={77} width={12} height={5} rx={2.5} fill={c.accent}/>
      <rect x={51} y={77} width={12} height={5} rx={2.5} fill={c.shade}/>
      <rect x={68} y={77} width={12} height={5} rx={2.5} fill={c.shade}/>
    </g>;
    case 'scFireZone': return <g data-fire-device="fire-zone">
      <rect x={17} y={18} width={86} height={76} rx={14} fill={c.base} {...outline}/>
      <rect x={24} y={54} width={72} height={33} rx={7} fill={c.accent} opacity={.07}/>
      <path d="M 23 47 H 52 V 25 M 76 25 V 59 H 97 M 52 66 V 87 M 23 68 H 52" fill="none" stroke={c.shade} strokeWidth={3} strokeLinecap="round" strokeLinejoin="round"/>
      {[[36,34],[87,42],[36,78],[76,76]].map(([x,y], i) => <g key={i}>
        <circle cx={x} cy={y} r={6} fill={c.highlight} stroke={c.accent} strokeWidth={1.5}/>
        <circle cx={x} cy={y} r={2.2} fill={c.accent}/>
      </g>)}
    </g>;
    default: return null;
  }
}
