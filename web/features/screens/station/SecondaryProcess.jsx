import React from 'react';

function FanRotor({x, y, radius = 24, p}) {
  const c = p.palette;
  return <g transform={`translate(${x} ${y}) scale(${radius/24})`}>
    <circle cx={0} cy={0} r={24} {...p.line} stroke={c.edge} fill={c.base} />
    <circle cx={0} cy={0} r={20} {...p.line} stroke={c.lens} fill={c.metal} />
    <path d="M 0 0 C -19 -11 -13 -28 -3 -17 L 0 0 C 19 -11 31 4 17 10 L 0 0 C 0 22 -19 23 -16 8 Z"
      {...p.line} stroke={c.edge} fill={c.accent} />
    <path d="M -16 -9 Q -20 0 -15 10 M 14 -12 Q 20 -4 18 5" {...p.line} stroke={c.highlight} strokeWidth={1.4} />
    <circle cx={0} cy={0} r={5} {...p.line} stroke={c.dark} fill={c.copper} />
    <circle cx={0} cy={0} r={1.8} fill={c.highlight} />
  </g>;
}
export function SecondaryProcess({kind, p, contactState}) {
  const {line, ink, fill} = p;
  const c = p.palette;
  const screen = <rect x={24} y={23} width={72} height={30} rx={3} {...line} />;
  const chassis = <rect x={14} y={13} width={92} height={80} rx={5} {...line} fill={fill} />;
  const ports = (xs, y) => xs.map(x => <rect key={x} x={x} y={y} width={10} height={12} rx={1} {...line} />);
  switch (kind) {
    case 'scProtectionIed': return <>{chassis}{screen}<path d="M 37 27 L 60 22 L 83 27 V 37 Q 81 48 60 52 Q 39 48 37 37 Z M 50 35 L 58 43 L 72 30 M 26 66 H 63 M 26 76 H 53" {...line} />
      {[78,93].map(x => <circle key={x} cx={x} cy={71} r={3} {...line} />)}</>;
    case 'scMergingUnit': return <>{chassis}<path d="M 25 30 H 49 L 62 44 H 91 M 25 45 H 49 L 62 44 M 25 60 H 49 L 62 44 M 83 37 L 91 44 L 83 51" {...line} />
      {ports([25,40,55,70,85],74)}</>;
    case 'scSmartTerminal': return <>{chassis}<path d="M 26 25 H 94 V 43 H 26 Z M 34 52 V 68 H 51 M 65 52 V 68 H 83 M 48 60 L 55 68 L 48 75 M 80 60 L 87 68 L 80 75" {...line} />
      {ports([27,44,61,78],78)}<path d="M 6 37 H 14 M 106 37 H 114" {...line} /></>;
    case 'scProcessSwitch': return <><rect x={10} y={30} width={100} height={53} rx={5} {...line} fill={fill} />
      {ports([20,35,50,65,80,95],56)}<path d="M 25 21 H 92 M 25 15 L 18 21 L 25 27 M 85 15 L 92 21 L 85 27 M 16 88 H 35 M 85 88 H 104" {...line} />
      {[23,38,53,68,83,98].map(x => <circle key={x} cx={x} cy={45} r={2} fill={ink} />)}</>;
    case 'scTimeClock': return <><circle cx={57} cy={52} r={33} {...line} fill={fill} /><path d="M 57 24 V 29 M 29 52 H 34 M 80 52 H 85 M 57 75 V 80 M 57 35 V 52 L 73 61 M 96 17 L 101 7 L 106 17 M 101 17 V 50 M 90 28 Q 83 17 90 6 M 112 28 Q 119 17 112 6 M 35 96 H 79" {...line} /></>;
    case 'scGateway': return <><path d="M 12 38 H 31 M 12 62 H 31 M 89 38 H 108 M 89 62 H 108" {...line} />
      <rect x={31} y={18} width={58} height={71} rx={7} {...line} fill={fill} /><path d="M 42 34 H 78 M 72 28 L 78 34 L 72 40 M 78 54 H 42 M 48 48 L 42 54 L 48 60 M 42 75 H 78" {...line} />
      {[15,22].map(x => <circle key={x} cx={x} cy={78} r={2} fill={ink} />)}</>;
    case 'scServer': return <><rect x={25} y={10} width={70} height={89} rx={5} {...line} fill={fill} />
      {[20,43,66].map(y => <g key={y}><rect x={33} y={y} width={54} height={17} rx={2} {...line} /><circle cx={41} cy={y+8} r={2} fill={ink} /><path d={`M 52 ${y+6} H 78 M 52 ${y+11} H 78`} {...line} /></g>)}
      <path d="M 35 90 H 85" {...line} /></>;
    case 'scPmu': return <>{chassis}<circle cx={51} cy={47} r={22} {...line} /><path d="M 29 47 H 73 M 51 25 V 69 M 51 47 L 66 33 M 59 35 L 66 33 L 64 40 M 82 26 V 65 M 82 45 H 95 M 93 40 L 98 45 L 93 50 M 27 81 H 94" {...line} /></>;
    case 'scSoftPlate': {
      const unknown = ['unknown','intermediate','invalid'].includes(contactState);
      const active = contactState === 'closed';
      return <g data-station-contact={contactState}><rect x={30} y={16} width={60} height={79} rx={5} {...line} fill={fill} />
        <circle cx={60} cy={33} r={7} {...line} fill={fill} /><circle cx={60} cy={78} r={7} {...line} fill={fill} />
        <path d={active ? 'M 60 36 V 74' : 'M 60 74 L 80 40'} {...line} strokeWidth={5} stroke={unknown ? p.unknown : ink} strokeDasharray={unknown || contactState === 'static' ? '4 3' : undefined} />
        <path d="M 48 7 H 72 M 48 103 H 72" {...line} /></g>;
    }
    case 'scFiberPort': return <><path d="M 10 53 H 34 M 86 53 H 110" {...line} /><rect x={34} y={34} width={52} height={39} rx={4} {...line} fill={fill} />
      <path d="M 41 34 V 24 H 77 V 34 M 45 45 H 59 V 63 H 45 Z M 65 45 H 78 V 63 H 65 Z M 24 37 Q 14 53 24 68 M 96 37 Q 106 53 96 68 M 43 87 H 77" {...line} /></>;
    case 'scPump': return <>
      <ellipse cx={61} cy={99} rx={48} ry={4} fill={c.shade} />
      <rect x={7} y={55} width={30} height={18} rx={3} {...line} stroke={c.edge} fill={c.metal} />
      <rect x={23} y={49} width={10} height={30} rx={2} {...line} stroke={c.edge} fill={c.shade} />
      <path d="M 71 46 V 18 H 111 V 32 H 86 V 53 Z" {...line} stroke={c.edge} fill={c.base} />
      <path d="M 77 39 V 24 H 108" {...line} stroke={c.highlight} strokeWidth={3} />
      <rect x={103} y={14} width={10} height={24} rx={2} {...line} stroke={c.edge} fill={c.metal} />
      <rect x={35} y={83} width={12} height={14} rx={2} {...line} stroke={c.edge} fill={c.dark} />
      <rect x={76} y={81} width={12} height={16} rx={2} {...line} stroke={c.edge} fill={c.dark} />
      <rect x={29} y={94} width={65} height={6} rx={2} {...line} stroke={c.edge} fill={c.metal} />
      <circle cx={60} cy={60} r={29} {...line} stroke={c.edge} fill={c.base} />
      <path d="M 34 67 A 27 27 0 0 0 83 76 L 78 64 A 20 20 0 0 1 43 56 Z" fill={c.shade} />
      <path d="M 39 48 A 24 24 0 0 1 73 38" {...line} stroke={c.highlight} strokeWidth={3} />
      <circle cx={60} cy={60} r={17} {...line} stroke={c.edge} fill={c.metal} />
      <path d="M 60 60 Q 42 48 51 46 M 60 60 Q 77 45 77 58 M 60 60 Q 66 78 52 75" {...line} />
      <circle cx={60} cy={60} r={5} {...line} stroke={c.dark} fill={c.copper} />
      {[43,77].map(x => <circle key={x} cx={x} cy={79} r={2} fill={c.highlight} />)}
    </>;
    case 'scFan': return <>
      <ellipse cx={60} cy={99} rx={45} ry={4} fill={c.shade} />
      <rect x={6} y={37} width={29} height={35} rx={3} {...line} stroke={c.edge} fill={c.metal} />
      <rect x={85} y={37} width={29} height={35} rx={3} {...line} stroke={c.edge} fill={c.metal} />
      {[13,102].map(x => <path key={x} d={`M ${x} 42 V 67`} {...line} stroke={c.highlight} strokeWidth={2} />)}
      <path d="M 38 80 L 33 95 H 47 L 51 82 M 69 82 L 73 95 H 87 L 82 80" {...line} stroke={c.edge} fill={c.dark} />
      <rect x={29} y={95} width={63} height={5} rx={2} fill={c.metal} />
      <FanRotor x={60} y={54} radius={35} p={p} />
      {[[-23,-23],[23,-23],[-23,23],[23,23]].map(([x,y]) =>
        <circle key={`${x}:${y}`} cx={60+x} cy={54+y} r={2} fill={c.highlight} />)}
    </>;
    case 'scValve': {
      const unresolved = !['open','closed'].includes(contactState);
      return <g data-station-contact={contactState}>
        <rect x={5} y={58} width={25} height={17} rx={2} {...line} stroke={c.edge} fill={c.metal} />
        <rect x={90} y={58} width={25} height={17} rx={2} {...line} stroke={c.edge} fill={c.metal} />
        <path d="M 28 47 L 60 66 L 28 85 Z" {...line} stroke={c.edge} fill={c.base} />
        <path d="M 92 47 L 60 66 L 92 85 Z" {...line} stroke={c.edge} fill={c.shade} />
        {[23,89].map(x => <g key={x}><rect x={x} y={45} width={8} height={43} rx={2} {...line} stroke={c.edge} fill={c.metal} />
          <path d={`M ${x+4} 51 V 56 M ${x+4} 78 V 82`} {...line} stroke={c.dark} strokeWidth={2} /></g>)}
        <rect x={56} y={28} width={8} height={29} rx={2} {...line} stroke={c.edge} fill={c.metal} />
        <rect x={49} y={45} width={22} height={11} rx={2} {...line} stroke={c.edge} fill={c.base} />
        <ellipse cx={60} cy={23} rx={23} ry={9} {...line} stroke={c.edge} fill={c.copper} />
        <ellipse cx={60} cy={23} rx={16} ry={5} {...line} stroke={c.dark} fill={c.highlight} />
        <path d="M 38 23 H 82 M 60 15 V 31" {...line} stroke={c.copper} strokeWidth={3} />
        <circle cx={60} cy={66} r={14} {...line} stroke={unresolved ? p.unknown : c.edge}
          fill={c.highlight} strokeDasharray={unresolved ? '2 3' : undefined} />
        {unresolved ? <text x={60} y={72} textAnchor="middle" fontFamily="Arial, sans-serif" fontSize={18} fontWeight={700} fill={p.unknown}>?</text>
          : <path d={contactState === 'closed' ? 'M 53 59 L 67 73 M 67 59 L 53 73' : 'M 52 66 H 68'} {...line} stroke={ink} strokeWidth={3} />}
      </g>;
    }
    case 'scDamper': {
      const unresolved = !['open','closed'].includes(contactState);
      return <g data-station-contact={contactState}>
        <rect x={6} y={28} width={108} height={55} rx={3} {...line} stroke={c.edge} fill={c.metal} />
        <rect x={24} y={22} width={73} height={67} rx={4} {...line} stroke={c.edge} fill={c.base} />
        <rect x={31} y={31} width={59} height={49} rx={2} {...line} stroke={c.edge} fill={c.dark} />
        <path d="M 12 35 V 76 M 108 35 V 76 M 34 26 H 87" {...line} stroke={c.highlight} strokeWidth={2} />
        <rect x={56} y={15} width={8} height={16} fill={c.metal} />
        <rect x={45} y={6} width={30} height={16} rx={3} {...line} stroke={c.edge} fill={c.shade} />
        <rect x={51} y={10} width={18} height={7} rx={2} fill={c.copper} />
        {[37,84].map(x => [26,84].map(y => <circle key={`${x}:${y}`} cx={x} cy={y} r={1.6} fill={c.highlight} />))}
        {unresolved ? <><circle cx={60} cy={55} r={15} {...line} stroke={p.unknown} fill={c.highlight} strokeDasharray="2 3" />
          <text x={60} y={61} textAnchor="middle" fontFamily="Arial, sans-serif" fontSize={18} fontWeight={700} fill={p.unknown}>?</text></>
          : <><path d={contactState === 'closed' ? 'M 60 33 V 77' : 'M 34 55 H 87'} {...line} stroke={c.metal} strokeWidth={9} />
            <path d={contactState === 'closed' ? 'M 60 33 V 77' : 'M 34 55 H 87'} {...line} stroke={ink} strokeWidth={3} />
            <circle cx={60} cy={55} r={5} {...line} stroke={c.edge} fill={c.copper} /></>}
      </g>;
    }
    case 'scAirFilter': return <>
      <rect x={6} y={33} width={108} height={44} rx={3} {...line} stroke={c.edge} fill={c.metal} />
      <rect x={28} y={21} width={64} height={68} rx={4} {...line} stroke={c.edge} fill={c.base} />
      <rect x={36} y={29} width={48} height={52} rx={1} {...line} stroke={c.edge} fill={c.highlight} />
      {[39,47,55,63,71].map(x => <path key={x} d={`M ${x} 31 L ${x+5} 40 L ${x} 48 L ${x+5} 57 L ${x} 66 L ${x+5} 79`}
        {...line} stroke={c.lens} strokeWidth={2} />)}
      <path d="M 36 29 H 84 M 36 81 H 84 M 31 27 V 82" {...line} stroke={c.shade} strokeWidth={3} />
      <path d="M 12 53 H 23 M 18 48 L 23 53 L 18 58 M 98 58 H 109 M 104 53 L 109 58 L 104 63" {...line} />
      {[33,87].map(x => [25,85].map(y => <circle key={`${x}:${y}`} cx={x} cy={y} r={1.8} fill={c.metal} />))}
    </>;
    case 'scDehumidifier': return <>
      <ellipse cx={60} cy={102} rx={37} ry={3} fill={c.shade} />
      <rect x={34} y={95} width={10} height={8} rx={2} fill={c.dark} />
      <rect x={77} y={95} width={10} height={8} rx={2} fill={c.dark} />
      <rect x={26} y={11} width={68} height={85} rx={8} {...line} stroke={c.edge} fill={c.base} />
      <path d="M 82 15 Q 90 16 90 24 V 84 Q 90 91 83 92 L 78 92 V 16 Z" fill={c.shade} />
      <path d="M 34 17 H 76" {...line} stroke={c.highlight} strokeWidth={3} />
      {[25,32,39].map(y => <rect key={y} x={36} y={y} width={47} height={3} rx={1.5} fill={c.lens} />)}
      <rect x={39} y={48} width={43} height={24} rx={4} {...line} stroke={c.edge} fill={c.screen} />
      <path d="M 60 51 C 57 56 51 59 51 63 C 51 71 69 71 69 63 C 69 59 63 56 60 51 Z"
        {...line} stroke={c.edge} fill={c.accent} strokeWidth={1.2} />
      <path d="M 56 60 Q 54 65 58 66" {...line} stroke={c.highlight} strokeWidth={1.5} />
      <rect x={34} y={79} width={51} height={11} rx={3} {...line} stroke={c.edge} fill={c.metal} />
      <path d="M 51 82 H 68" {...line} stroke={c.dark} strokeWidth={2} />
    </>;
    case 'scHeater': return <>
      <rect x={6} y={55} width={16} height={14} rx={2} {...line} stroke={c.edge} fill={c.metal} />
      <rect x={98} y={55} width={16} height={14} rx={2} {...line} stroke={c.edge} fill={c.metal} />
      <rect x={18} y={37} width={84} height={49} rx={5} {...line} stroke={c.edge} fill={c.base} />
      <rect x={25} y={44} width={70} height={35} rx={3} {...line} stroke={c.edge} fill={c.highlight} />
      <path d="M 30 63 H 35 L 41 49 L 49 73 L 57 49 L 65 73 L 73 49 L 81 73 L 87 63 H 91"
        {...line} stroke={c.copper} strokeWidth={4} />
      <path d="M 28 83 H 91" {...line} stroke={c.shade} strokeWidth={3} />
      <rect x={39} y={25} width={42} height={9} rx={3} {...line} stroke={c.edge} fill={c.metal} />
      <path d="M 39 20 C 33 15 42 12 38 7 M 61 20 C 55 15 64 12 60 7 M 83 20 C 77 15 86 12 82 7" {...line} />
      {[22,98].map(x => [42,81].map(y => <circle key={`${x}:${y}`} cx={x} cy={y} r={1.7} fill={c.dark} />))}
      <path d="M 29 89 H 91" {...line} stroke={c.metal} strokeWidth={3} />
    </>;
    case 'scHeatExchanger': return <>
      <rect x={26} y={17} width={68} height={77} rx={6} {...line} stroke={c.edge} fill={c.base} />
      <path d="M 80 22 H 89 V 88 H 80 Z" fill={c.shade} />
      <rect x={34} y={24} width={43} height={64} rx={2} {...line} stroke={c.edge} fill={c.metal} />
      {[39,47,55,63,71].map(x => <path key={x} d={`M ${x} 27 V 85`} {...line} stroke={c.lens} strokeWidth={3} />)}
      <path d="M 7 31 H 39 V 79 H 112" {...line} stroke={c.edge} strokeWidth={7} />
      <path d="M 7 31 H 39 V 79 H 112" {...line} stroke={c.copper} strokeWidth={4} />
      <path d="M 7 79 H 81 V 31 H 112" {...line} stroke={c.edge} strokeWidth={7} />
      <path d="M 7 79 H 81 V 31 H 112" {...line} stroke={c.accent} strokeWidth={4} />
      {[7,107].map(x => [25,73].map(y => <rect key={`${x}:${y}`} x={x} y={y} width={7} height={12} rx={1}
        {...line} stroke={c.edge} fill={c.metal} />))}
      <path d="M 46 44 H 74 M 46 65 H 74" {...line} stroke={c.highlight} strokeWidth={1.5} />
      {[31,89].map(x => [21,90].map(y => <circle key={`${x}:${y}`} cx={x} cy={y} r={1.5} fill={c.dark} />))}
    </>;
    default: return null;
  }
}
