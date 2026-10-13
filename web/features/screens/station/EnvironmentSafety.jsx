import React from 'react';

// Fixed 120 × 108 equipment illustrations; badges carry observed state.
export function EnvironmentSafety({kind, p = {}}) {
  const fill = p.fill && p.fill !== 'none' ? p.fill : '#f1f5f9', ink = p.ink || '#475569';
  const c = p.palette || {base: fill, shade: fill, highlight: '#ffffff', accent: ink,
    edge: ink, dark: ink, lens: ink, metal: fill, copper: ink, screen: '#e2e8f0'};
  const line = {stroke: c.edge, strokeWidth: Math.max(.6, (p.line?.strokeWidth ?? 2) * .7),
    fill: 'none', strokeLinecap: 'round', strokeLinejoin: 'round', vectorEffect: 'non-scaling-stroke'};
  const detail = {...line, strokeWidth: Math.max(.5, (p.line?.strokeWidth ?? 2) * .45)};
  const shadow = <ellipse cx={60} cy={100} rx={30} ry={3} fill={c.dark} opacity={.065}/>;
  const circle = (x, y, r, extra = {}) => <circle cx={x} cy={y} r={r} {...line} {...extra}/>;
  const drop = (x, y, oil = false) => <g transform={'translate(' + x + ' ' + y + ')'}>
    <path d="M 0 -12 C -3 -7 -8 -2 -8 3 C -8 14 8 14 8 3 C 8 -2 3 -7 0 -12 Z" fill={c.accent}/>
    <path d="M -4 2 Q -5 7 -1 8" fill="none" stroke={c.highlight} strokeWidth={2} strokeLinecap="round" opacity={.7}/>
    {oil && <path d="M -3 0 H 3" fill="none" stroke={c.highlight} strokeWidth={2}/>}</g>;
  const probe = inner => <>{shadow}
    <path d="M 60 11 V 24" fill="none" stroke={c.metal} strokeWidth={7} strokeLinecap="round"/>
    <rect x={46} y={7} width={28} height={7} rx={3.5} fill={c.accent}/>
    <rect x={32} y={22} width={56} height={68} rx={16} {...line} fill={c.base}/>
    <path d="M 32 48 H 39 V 75 Q 39 84 48 84 H 76 Q 84 84 88 78 V 74 Q 88 90 72 90 H 48 Q 32 90 32 74 Z" fill={c.shade}/>
    <rect x={41} y={31} width={38} height={42} rx={10} fill={c.highlight}/>
    {inner}
    {[47,56,65,74].map(x => <rect key={x} x={x} y={79} width={4} height={6} rx={2} fill={c.accent} opacity={.65}/>)}
    <rect x={53} y={91} width={14} height={6} rx={2.5} fill={c.metal}/>
  </>;
  switch (kind) {
    case 'scClimateSensor': return <g data-station-device="climate">{probe(<>
      <path d="M 48 41 V 56 A 8 8 0 1 0 58 56 V 41 A 5 5 0 0 0 48 41 Z" fill={c.shade}/>
      <path d="M 53 43 V 60" fill="none" stroke={c.accent} strokeWidth={3.5} strokeLinecap="round"/>
      <circle cx={53} cy={62} r={4.5} fill={c.accent}/>
      <g transform="translate(73 50) scale(.6)">{drop(0, 0)}</g>
    </>)}</g>;
    case 'scWaterLeak': return <g data-station-device="water-leak">{shadow}{drop(60, 32)}
      <rect x={18} y={65} width={84} height={23} rx={10} {...line} fill={c.base}/>
      <path d="M 20 77 H 100 V 80 Q 100 88 91 88 H 29 Q 20 88 20 80 Z" fill={c.shade}/>
      <rect x={29} y={72} width={62} height={5} rx={2.5} fill={c.highlight}/>
      {[30,43,77,90].map(x => <rect key={x} x={x} y={88} width={4} height={9} rx={1.5} fill={c.metal}/>)}
    </g>;
    case 'scSf6Sensor': return <g data-station-device="sf6">{probe(<>
      <path d="M 48 42 L 60 35 L 72 42 V 56 L 60 63 L 48 56 Z" fill={c.shade} stroke={c.accent} strokeWidth={1.5}/>
      <path d="M 48 42 L 60 49 L 72 42 M 60 49 V 63" fill="none" stroke={c.accent} strokeWidth={1.5}/>
      {[[48,42],[60,35],[72,42],[48,56],[60,63],[72,56]].map(([x,y]) => <circle key={x + '-' + y} cx={x} cy={y} r={2.3} fill={c.accent}/>)}
    </>)}</g>;
    case 'scOxygenSensor': return <g data-station-device="oxygen">{probe(<>
      <circle cx={52} cy={49} r={10} fill={c.shade}/><circle cx={68} cy={49} r={10} fill={c.accent}/>
      <circle cx={49} cy={46} r={3} fill={c.highlight}/><circle cx={65} cy={46} r={3} fill={c.highlight}/>
      <rect x={50} y={64} width={20} height={3} rx={1.5} fill={c.shade}/>
    </>)}</g>;
    case 'scHydrogenSensor': return <g data-station-device="hydrogen">{probe(<>
      <path d="M 50 46 H 70 M 50 51 H 70" fill="none" stroke={c.accent} strokeWidth={2.5}/>
      <circle cx={48} cy={49} r={7} fill={c.shade} stroke={c.accent} strokeWidth={1.4}/><circle cx={72} cy={49} r={7} fill={c.accent}/>
      <circle cx={46} cy={47} r={2} fill={c.highlight}/><circle cx={70} cy={47} r={2} fill={c.highlight}/>
      <rect x={49} y={64} width={22} height={3} rx={1.5} fill={c.shade}/>
    </>)}</g>;
    case 'scWindSensor': return <g data-station-device="wind">{shadow}
      <rect x={55} y={39} width={10} height={56} rx={4} {...detail} fill={c.metal}/>
      <rect x={39} y={94} width={42} height={5} rx={2.5} fill={c.shade}/>
      <path d="M 60 40 L 32 25 M 60 40 L 90 24 M 60 40 V 14" fill="none" stroke={c.dark} strokeWidth={3} strokeLinecap="round"/>
      <circle cx={60} cy={40} r={7} fill={c.accent}/>
      <path d="M 21 24 Q 21 12 32 15 Q 43 19 38 30 Z M 81 24 Q 85 12 97 18 Q 104 23 97 33 Z M 50 12 Q 59 3 69 12 V 17 H 50 Z" {...line} fill={c.base}/>
      <path d="M 66 68 H 90 L 85 62 L 106 68 L 85 75 L 90 70 H 66 Z" fill={c.accent}/>
    </g>;
    case 'scRainSensor': return <g data-station-device="rain">{shadow}
      <rect x={39} y={49} width={42} height={45} rx={8} {...line} fill={c.base}/>
      <path d="M 65 51 H 81 V 86 Q 81 94 73 94 H 65 Z" fill={c.shade}/>
      <path d="M 23 35 H 97 L 80 52 H 40 Z" {...line} fill={c.base}/>
      <ellipse cx={60} cy={35} rx={37} ry={7} {...detail} fill={c.shade}/>
      <ellipse cx={60} cy={35} rx={29} ry={3.5} fill={c.dark}/>
      <rect x={49} y={65} width={23} height={13} rx={4} fill={c.highlight}/>
      <path d="M 54 72 H 66" fill="none" stroke={c.accent} strokeWidth={2.5} strokeLinecap="round"/>
      {[37,60,83].map((x,i) => <path key={x} d={'M ' + x + ' ' + (9 + i % 2 * 5) + ' L ' + (x - 3) + ' ' + (18 + i % 2 * 5)} fill="none" stroke={c.accent} strokeWidth={2.5} strokeLinecap="round"/>)}
      <rect x={45} y={94} width={30} height={5} rx={2.5} fill={c.metal}/>
    </g>;
    case 'scOilLeak': return <g data-station-device="oil-leak">{shadow}{drop(60, 38, true)}
      <rect x={19} y={70} width={82} height={23} rx={8} {...line} fill={c.base}/>
      <rect x={26} y={77} width={68} height={7} rx={3.5} fill={c.shade}/>
      <rect x={33} y={78.5} width={54} height={4} rx={2} fill={c.dark}/>
      <rect x={27} y={93} width={5} height={5} rx={1.5} fill={c.metal}/><rect x={88} y={93} width={5} height={5} rx={1.5} fill={c.metal}/>
    </g>;
    case 'scPressureSensor': return <g data-station-device="pressure">{shadow}
      <rect x={52} y={72} width={16} height={16} rx={3} {...detail} fill={c.metal}/>
      <rect x={45} y={85} width={30} height={8} rx={3} fill={c.accent}/><rect x={52} y={93} width={16} height={5} rx={1.5} fill={c.metal}/>
      {circle(60,43,31,{fill:c.base})}{circle(60,43,24,{fill:c.highlight,stroke:c.shade,strokeWidth:2})}
      <path d="M 42 50 V 42 Q 45 33 50 38 L 56 48 Q 61 57 66 44 L 72 36 Q 77 31 79 42" fill="none" stroke={c.accent} strokeWidth={3} strokeLinecap="round"/>
      <rect x={46} y={59} width={28} height={3} rx={1.5} fill={c.shade}/>
    </g>;
    case 'scDoorContact': return <g data-station-device="door-contact">{shadow}
      <rect x={23} y={13} width={64} height={84} rx={7} {...line} fill={c.metal}/>
      <rect x={30} y={21} width={50} height={69} rx={4} fill={c.base}/>
      <rect x={36} y={28} width={33} height={48} rx={4} fill={c.highlight} opacity={.5}/>
      <rect x={64} y={55} width={9} height={4} rx={2} fill={c.dark}/>
      <rect x={74} y={32} width={10} height={27} rx={3} {...detail} fill={c.accent}/>
      <rect x={92} y={32} width={10} height={27} rx={3} {...detail} fill={c.base}/>
      <path d="M 97 40 V 51" fill="none" stroke={c.accent} strokeWidth={2} strokeLinecap="round"/>
    </g>;
    case 'scCardReader': return <g data-station-device="card-reader">{shadow}
      <rect x={25} y={11} width={46} height={85} rx={13} {...line} fill={c.base}/>
      <rect x={32} y={19} width={32} height={64} rx={8} fill={c.dark}/>
      <rect x={36} y={25} width={24} height={15} rx={4} fill={c.screen}/>
      {[47,56,65].map(y => <rect key={y} x={38} y={y} width={19} height={3} rx={1.5} fill={c.accent}/>)}
      <rect x={54} y={58} width={45} height={31} rx={6} {...detail} fill={c.highlight}/>
      <rect x={61} y={66} width={12} height={11} rx={2.5} fill={c.copper}/>
      <path d="M 79 67 H 91 M 79 73 H 88" fill="none" stroke={c.shade} strokeWidth={2} strokeLinecap="round"/>
      <path d="M 82 23 Q 96 31 82 39 M 77 27 Q 85 31 77 35" fill="none" stroke={c.accent} strokeWidth={2.5} strokeLinecap="round"/>
    </g>;
    case 'scInfraredBeam': return <g data-station-device="infrared-beam">
      <ellipse cx={24} cy={99} rx={17} ry={3} fill={c.dark} opacity={.06}/><ellipse cx={96} cy={99} rx={17} ry={3} fill={c.dark} opacity={.06}/>
      {[12,84].map(x => <g key={x}>
        <rect x={x} y={18} width={24} height={77} rx={9} {...line} fill={c.base}/>
        <rect x={x + 4} y={27} width={16} height={57} rx={6} fill={c.dark}/>
        {[42,68].map(y => <g key={y}><circle cx={x + 12} cy={y} r={6} fill={c.lens}/><circle cx={x + 10} cy={y - 2} r={1.7} fill={c.highlight} opacity={.65}/></g>)}
      </g>)}
      {[42,68].map(y => <path key={y} d={'M 39 ' + y + ' H 81'} fill="none" stroke={c.accent} strokeWidth={1.8} strokeDasharray="3 4" opacity={.5}/>)}
    </g>;
    case 'scMotionDetector': return <g data-station-device="motion-detector">{shadow}
      <rect x={35} y={12} width={50} height={63} rx={19} {...line} fill={c.base}/>
      <path d="M 37 52 H 83 V 55 Q 83 74 64 74 H 56 Q 37 74 37 55 Z" fill={c.shade}/>
      <path d="M 42 35 Q 60 23 78 35 V 47 Q 60 59 42 47 Z" fill={c.lens}/>
      <path d="M 48 34 V 50 M 56 31 V 53 M 64 31 V 53 M 72 34 V 50" fill="none" stroke={c.highlight} strokeWidth={1.5} opacity={.5}/>
      <path d="M 36 83 Q 60 70 84 83 M 25 96 Q 60 76 95 96" fill="none" stroke={c.accent} strokeWidth={2} strokeLinecap="round" opacity={.7}/>
    </g>;
    case 'scFenceDetector': return <g data-station-device="fence-detector">
      <path d="M 20 17 V 96 M 50 17 V 96 M 80 17 V 96" fill="none" stroke={c.metal} strokeWidth={5} strokeLinecap="round"/>
      {[29,46,63,80].map(y => <path key={y} d={'M 15 ' + y + ' H 101'} fill="none" stroke={c.accent} strokeWidth={2.2} strokeLinecap="round" opacity={.7}/>)}
      <rect x={72} y={53} width={37} height={43} rx={10} {...line} fill={c.base}/>
      <rect x={79} y={61} width={23} height={26} rx={5} fill={c.dark}/>
      <path d="M 93 65 L 84 76 H 94 L 88 84" fill="none" stroke={c.accent} strokeWidth={2.3} strokeLinecap="round" strokeLinejoin="round"/>
    </g>;
    case 'scPanicButton': return <g data-station-device="panic-button">{shadow}
      <rect x={25} y={14} width={70} height={82} rx={17} {...line} fill={c.base}/>
      <path d="M 25 59 H 31 V 75 Q 31 90 46 90 H 81 Q 92 90 95 80 Q 95 96 79 96 H 41 Q 25 96 25 80 Z" fill={c.shade}/>
      <circle cx={60} cy={51} r={24} fill={c.shade}/><circle cx={60} cy={50} r={18} fill={c.accent} stroke={c.highlight} strokeWidth={1.2}/>
      <path d="M 60 40 V 52" fill="none" stroke={c.highlight} strokeWidth={3} strokeLinecap="round"/><circle cx={60} cy={59} r={1.8} fill={c.highlight}/>
      <rect x={43} y={81} width={34} height={4} rx={2} fill={c.highlight} opacity={.75}/>
    </g>;
    case 'scCamera': return <g data-station-device="camera">
      <path d="M 51 54 V 70 Q 51 77 43 77 H 29 V 91" fill="none" stroke={c.metal} strokeWidth={8} strokeLinecap="round" strokeLinejoin="round"/>
      <rect x={16} y={86} width={26} height={10} rx={4} {...detail} fill={c.shade}/>
      <rect x={15} y={24} width={78} height={33} rx={12} {...line} fill={c.base}/>
      <path d="M 17 44 H 91 V 47 Q 91 57 79 57 H 27 Q 17 57 17 47 Z" fill={c.shade}/>
      <rect x={23} y={29} width={47} height={5} rx={2.5} fill={c.highlight} opacity={.8}/>
      <ellipse cx={88} cy={40.5} rx={15} ry={19} {...detail} fill={c.dark}/>
      <ellipse cx={89} cy={40.5} rx={10.5} ry={13.5} fill={c.lens}/><ellipse cx={91} cy={40.5} rx={6.5} ry={8.5} fill={c.dark}/>
      <ellipse cx={88} cy={36} rx={2.5} ry={3.5} fill={c.highlight} opacity={.75}/>
      <path d="M 20 21 H 90 Q 99 21 102 27" fill="none" stroke={c.base} strokeWidth={5} strokeLinecap="round"/>
    </g>;
    default: return null;
  }
}
