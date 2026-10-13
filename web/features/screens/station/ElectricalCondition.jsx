import React from 'react';

const valid = (input, meanings) => input?.status === 'current' && meanings.includes(input.meaning) ? input.meaning : input ? 'unknown' : 'static';
function Indeterminate({x, y, p}) {
  return <g data-station-indeterminate="true"><circle cx={x} cy={y} r={8} stroke={p.unknown} fill={p.fill} strokeWidth={1.4} />
    <text x={x} y={y+1} dominantBaseline="middle" textAnchor="middle" fill={p.unknown} fontSize={11} fontWeight={600}>?</text></g>;
}
function Contact({state, p, x = 60, y = 51, size = 25}) {
  const unresolved = ['unknown','intermediate','invalid'].includes(state);
  return <g data-station-contact={state}>
    <path d={`M ${x} ${y-size} V ${y-14} M ${x} ${y+14} V ${y+size}`} {...p.line} />
    <circle cx={x} cy={y-14} r={2} {...p.line} fill={p.fill} />
    <circle cx={x} cy={y+14} r={2} {...p.line} fill={p.fill} />
    <path d={state === 'closed' ? `M ${x} ${y+12} V ${y-12}` : state === 'intermediate'
      ? `M ${x} ${y+12} L ${x+12} ${y-7}` : `M ${x} ${y+12} L ${x+21} ${y-10}`}
      {...p.line} stroke={unresolved ? p.unknown : p.ink} strokeDasharray={unresolved || state === 'static' ? '3 3' : undefined} />
    {['unknown','invalid'].includes(state) && <Indeterminate x={x+26} y={y} p={p} />}
    {state === 'intermediate' && <path d={`M ${x-9} ${y-3} H ${x-3} M ${x-9} ${y+3} H ${x-3}`} {...p.line} />}
  </g>;
}
// Material colours identify the equipment type. Live supply and quality remain
// in the caller's state badges and connecting lines, not cabinet decorations.
const powerPalette = p => p.palette ?? {base: p.fill, shade: p.fill, highlight: p.fill,
  accent: p.fill, edge: p.ink, dark: p.ink, lens: p.fill, metal: p.fill, copper: p.ink, screen: p.fill};

function Converter({kind, p}) {
  const c = powerPalette(p), edge = {...p.line, stroke: c.edge}, detail = {...p.line, stroke: c.dark};
  const rectifier = kind === 'scRectifier';
  return <><path d="M 8 54 H 22 M 98 54 H 112" {...p.line} />
    <rect x={22} y={14} width={76} height={80} rx={5} {...edge} fill={c.base} />
    <path d="M 24 91 L 96 18 V 88 Q 96 92 92 92 H 24 Z" fill={c.accent} />
    <path d="M 27 20 H 86 M 27 20 V 74" {...edge} stroke={c.highlight} strokeWidth={2.4} />
    <path d="M 22 94 L 98 14" {...edge} />
    <rect x={18} y={48} width={8} height={12} rx={2} {...edge} fill={c.copper} />
    <rect x={94} y={48} width={8} height={12} rx={2} {...edge} fill={c.copper} />
    {rectifier ? <>
      <path d="M 31 36 C 35 25 41 25 45 36 S 55 47 59 36" {...detail} />
      <path d="M 65 68 H 88 M 65 75 H 73 M 81 75 H 88" {...detail} />
    </> : <>
      <path d="M 31 30 H 54 M 31 37 H 39 M 47 37 H 54" {...detail} />
      <path d="M 62 71 C 66 60 72 60 76 71 S 86 82 90 71" {...detail} />
    </>}
    <path d="M 29 81 V 86 M 34 76 V 86 M 86 22 V 27 M 91 22 V 32" {...edge} stroke={c.metal} strokeWidth={1.5} />
    <circle cx={29} cy={21} r={1.5} fill={c.metal} /><circle cx={91} cy={87} r={1.5} fill={c.metal} />
  </>;
}

function PowerBody({kind, p}) {
  const c = powerPalette(p), edge = {...p.line, stroke: c.edge}, detail = {...p.line, stroke: c.dark};
  switch (kind) {
    case 'scBatteryCell': return <>
      <rect x={25} y={25} width={70} height={68} rx={6} {...edge} fill={c.base} />
      <path d="M 85 28 H 90 Q 94 28 94 33 V 86 Q 94 92 88 92 H 85 Z" fill={c.shade} />
      <path d="M 30 88 V 40 M 31 89 H 81" {...edge} stroke={c.highlight} strokeWidth={2.4} />
      <rect x={25} y={25} width={70} height={12} rx={4} {...edge} fill={c.dark} />
      <rect x={35} y={14} width={14} height={13} rx={2} {...edge} fill={c.copper} />
      <rect x={71} y={14} width={14} height={13} rx={2} {...edge} fill={c.copper} />
      <path d="M 38 18 H 46 M 74 18 H 82" {...edge} stroke={c.highlight} strokeWidth={1.3} />
      <path d="M 37 45 H 49 M 43 39 V 51 M 72 45 H 84" {...detail} />
      <rect x={35} y={56} width={50} height={20} rx={3} fill={c.shade} />
      <path d="M 44 65 H 53 M 47 61 V 69 M 67 65 H 76 M 60 59 L 55 66 H 61 L 58 72" {...detail} strokeWidth={1.4} />
      <path d="M 39 82 H 81 M 45 86 H 75" {...edge} stroke={c.metal} strokeWidth={1.4} />
    </>;
    case 'scRectifier': case 'scInverter': return <Converter kind={kind} p={p} />;
    case 'scStaticBypass': return <>
      <path d="M 10 83 H 35 M 85 83 H 110 M 24 83 V 24 H 96 V 83" {...p.line} />
      <rect x={35} y={61} width={50} height={40} rx={4} {...edge} fill={c.base} />
      <path d="M 76 64 H 81 Q 84 64 84 68 V 94 Q 84 100 78 100 H 76 Z" fill={c.shade} />
      <path d="M 39 65 H 71 M 39 65 V 94" {...edge} stroke={c.highlight} strokeWidth={1.6} />
      <rect x={42} y={70} width={35} height={17} rx={2} {...edge} fill={c.dark} />
      <path d="M 47 78 H 72 M 49 92 H 70" {...edge} stroke={c.metal} strokeWidth={1.5} />
      <path d="M 37 24 H 51 M 51 15 L 67 24 L 51 33 Z M 67 24 H 83 M 71 11 V 24" {...edge} fill={c.accent} />
      <rect x={31} y={78} width={6} height={10} rx={1} {...edge} fill={c.copper} />
      <rect x={83} y={78} width={6} height={10} rx={1} {...edge} fill={c.copper} />
    </>;
    case 'scAts': return <>
      <rect x={27} y={25} width={66} height={67} rx={5} {...edge} fill={c.base} />
      <path d="M 83 28 H 89 Q 92 28 92 32 V 86 Q 92 91 86 91 H 83 Z" fill={c.shade} />
      <path d="M 31 30 H 81 M 31 30 V 70" {...edge} stroke={c.highlight} strokeWidth={1.7} />
      <rect x={33} y={76} width={47} height={10} rx={2} fill={c.dark} />
      <path d="M 39 81 H 49 M 56 81 H 72" {...edge} stroke={c.metal} strokeWidth={1.4} />
      <path d="M 21 11 V 33 H 43 M 99 11 V 33 H 77 M 60 69 V 101" {...p.line} />
      <path d="M 60 67 L 38 38 M 60 67 L 82 38" {...detail} strokeDasharray="3 3" />
      <circle cx={44} cy={33} r={3} {...edge} fill={c.copper} />
      <circle cx={76} cy={33} r={3} {...edge} fill={c.copper} />
      <circle cx={60} cy={68} r={3} {...edge} fill={c.copper} />
      <path d="M 37 57 Q 59 45 80 57 M 75 50 L 81 57 L 73 61" {...detail} />
      <path d="M 20 82 H 24 M 20 89 H 24" {...p.line} />
    </>;
    case 'scSts': return <>
      <path d="M 23 8 V 29 M 97 8 V 29 M 23 69 V 82 H 97 V 69 M 60 82 V 101" {...p.line} />
      {[23,97].map(x => <g key={x}>
        <rect x={x-13} y={29} width={26} height={40} rx={3} {...edge} fill={c.base} />
        <path d={`M ${x+6} 32 H ${x+10} V 66 H ${x+6} Z`} fill={c.shade} />
        <path d={`M ${x-10} 33 H ${x+4} M ${x-10} 33 V 63`} {...edge} stroke={c.highlight} strokeWidth={1.4} />
        <rect x={x-5} y={24} width={10} height={6} rx={1} {...edge} fill={c.copper} />
        <rect x={x-5} y={68} width={10} height={6} rx={1} {...edge} fill={c.copper} />
        <path d={`M ${x-8} 42 L ${x+7} 50 L ${x-8} 58 Z M ${x+7} 39 V 61 M ${x+7} 50 L ${x+16} 42`} {...detail} fill={c.accent} />
      </g>)}
      <rect x={43} y={35} width={34} height={30} rx={3} {...edge} fill={c.accent} />
      <rect x={48} y={40} width={24} height={13} rx={2} fill={c.dark} />
      <path d="M 52 46 H 67 M 51 58 H 55 M 59 58 H 63 M 67 58 H 70" {...edge} stroke={c.metal} strokeWidth={1.3} />
      <path d="M 36 48 H 43 M 77 48 H 84 M 36 60 H 43 M 77 60 H 84" {...p.line} strokeDasharray="3 3" />
    </>;
    case 'scInsulationMonitor': return <>
      <path d="M 22 12 H 98 M 22 21 H 98 M 40 21 V 36 M 80 21 V 36 M 60 75 V 88 M 44 88 H 76 M 49 95 H 71 M 55 101 H 65" {...p.line} />
      <rect x={31} y={36} width={58} height={40} rx={5} {...edge} fill={c.base} />
      <path d="M 82 39 H 85 Q 88 39 88 43 V 70 Q 88 75 82 75 Z" fill={c.shade} />
      <path d="M 35 40 H 77 M 35 40 V 68" {...edge} stroke={c.highlight} strokeWidth={1.5} />
      <rect x={38} y={44} width={43} height={22} rx={3} {...edge} fill={c.dark} />
      <path d="M 42 55 H 47 L 51 49 L 56 61 L 61 49 L 66 61 L 71 55 H 77" {...edge} stroke={c.screen} strokeWidth={1.5} />
      <path d="M 43 71 H 74" {...edge} stroke={c.metal} strokeWidth={1.4} />
      <rect x={36} y={32} width={8} height={6} rx={1} {...edge} fill={c.copper} />
      <rect x={76} y={32} width={8} height={6} rx={1} {...edge} fill={c.copper} />
    </>;
    case 'scDcBranchMonitor': return <>
      <path d="M 10 17 H 110 M 27 17 V 93 M 60 17 V 93 M 93 17 V 93 M 20 93 H 34 M 53 93 H 67 M 86 93 H 100" {...p.line} />
      {[27,60,93].map(x => <g key={x}>
        <rect x={x-10} y={36} width={20} height={32} rx={3} {...edge} fill={c.base} />
        <path d={`M ${x+5} 39 H ${x+8} V 64 Q ${x+8} 67 ${x+5} 67 Z`} fill={c.shade} />
        <path d={`M ${x-7} 40 H ${x+3} M ${x-7} 40 V 62`} {...edge} stroke={c.highlight} strokeWidth={1.2} />
        <rect x={x-6} y={44} width={12} height={15} rx={1.5} fill={c.dark} />
        <path d={`M ${x-3} 49 H ${x+3} M ${x-3} 54 H ${x+3}`} {...edge} stroke={c.screen} strokeWidth={1.2} />
        <rect x={x-4} y={31} width={8} height={6} rx={1} {...edge} fill={c.copper} />
        <rect x={x-4} y={67} width={8} height={6} rx={1} {...edge} fill={c.copper} />
        <path d={`M ${x-4} 63 H ${x+3}`} {...edge} stroke={c.metal} strokeWidth={1.2} />
      </g>)}
    </>;
    default: return null;
  }
}
export function ElectricalCondition({kind, p, contactState, statuses}) {
  const {line, fill, ink} = p;
  switch (kind) {
    case 'scWithdrawableBreaker': {
      const racking = valid(statuses.racking, ['rackedIn','rackedOut','test']);
      const shift = racking === 'rackedOut' ? 20 : racking === 'test' ? 10 : 0;
      const trip = valid(statuses.trip, ['active','inactive']);
      const energy = valid(statuses.storedEnergy, ['active','inactive']);
      const earthing = valid(statuses.earthing, ['earthed','open']);
      return <><path d="M 23 12 H 89 V 96 H 23 M 23 83 H 99 M 32 92 H 100" {...line} strokeDasharray="4 3" />
        <path d="M 60 5 V 22 M 60 80 V 102 M 23 38 H 35 M 23 67 H 35" {...line} />
        <g transform={`translate(${shift} 0)`} data-station-racking={racking}>
          <rect x={35} y={22} width={50} height={59} rx={3} {...line} fill={fill} strokeDasharray={racking === 'unknown' ? '3 3' : undefined} />
          <rect x={47} y={37} width={26} height={28} {...line} fill={contactState === 'closed' ? ink : fill} />
          <Contact state={contactState} p={p} size={29} />
          <circle cx={43} cy={87} r={4} {...line} fill={fill} /><circle cx={77} cy={87} r={4} {...line} fill={fill} />
        </g>
        {racking === 'unknown' && <Indeterminate x={102} y={89} p={p} />}
        {trip !== 'static' && <g data-station-trip={trip}><path d="M 12 31 L 7 43 H 15 L 10 53" {...line}
          stroke={trip === 'unknown' ? p.unknown : trip === 'active' ? '#dc2626' : ink} strokeDasharray={trip === 'unknown' ? '2 2' : undefined} />
          {trip === 'unknown' && <Indeterminate x={11} y={67} p={p} />}</g>}
        {energy !== 'static' && <path data-station-stored-energy={energy} d={energy === 'active' ? 'M 94 22 V 27 L 101 30 L 94 33 L 101 36 L 94 39 L 101 42 V 47'
          : 'M 94 22 V 28 L 101 33 L 94 38 L 101 43 L 94 48 L 101 53 V 59'} {...line}
          stroke={energy === 'unknown' ? p.unknown : ink} strokeDasharray={energy === 'unknown' ? '2 2' : undefined} />}
        {earthing !== 'static' && <g data-station-earthing={earthing}>
          <path d={earthing === 'earthed' ? 'M 11 79 V 93' : 'M 11 93 L 19 82'} {...line}
            stroke={earthing === 'unknown' ? p.unknown : ink} strokeDasharray={earthing === 'unknown' ? '2 2' : undefined} />
          <path d="M 11 95 V 99 M 3 99 H 19 M 6 103 H 16" {...line} stroke={earthing === 'unknown' ? p.unknown : ink} />
          {earthing === 'unknown' && <Indeterminate x={11} y={83} p={p} />}
        </g>}
      </>;
    }
    case 'scThreePositionSwitch': {
      const unresolved = ['unknown','intermediate','invalid'].includes(contactState);
      const path = contactState === 'closed' ? 'M 60 65 V 31' : contactState === 'earthed' ? 'M 60 65 L 94 65'
        : contactState === 'intermediate' ? 'M 60 65 L 77 35' : 'M 60 65 L 89 38';
      return <g data-station-contact={contactState}><path d="M 60 6 V 28 M 60 68 V 102 M 95 65 V 79 M 82 79 H 108 M 86 85 H 104 M 90 91 H 100" {...line} />
        {[ [60,29],[60,65],[94,65] ].map(([x,y]) => <circle key={`${x}-${y}`} cx={x} cy={y} r={3} {...line} fill={fill} />)}
        <path d={path} {...line} stroke={unresolved ? p.unknown : ink} strokeDasharray={unresolved || contactState === 'static' ? '3 3' : undefined} />
        <path d="M 34 40 Q 20 57 34 73" {...line} strokeDasharray="2 3" />
        {unresolved && <Indeterminate x={40} y={54} p={p} />}
      </g>;
    }
    case 'scTapChanger': return <><path d="M 30 12 V 96 M 88 12 V 96 M 30 26 H 53 M 30 44 H 53 M 30 62 H 53 M 30 80 H 53 M 88 55 L 65 39 M 65 39 V 48 M 65 39 H 74" {...line} />
      {[26,44,62,80].map(y => <circle key={y} cx={56} cy={y} r={3} {...line} fill={fill} />)}
      <path d="M 12 20 V 86 M 7 26 L 12 20 L 17 26 M 7 80 L 12 86 L 17 80" {...line} /></>;
    case 'scBatteryCell': case 'scRectifier': case 'scInverter': case 'scStaticBypass':
    case 'scAts': case 'scSts': case 'scInsulationMonitor': case 'scDcBranchMonitor':
      return <PowerBody kind={kind} p={p} />;
    case 'scGasRelay': return <><path d="M 9 49 H 28 M 92 49 H 111" {...line} /><rect x={28} y={25} width={64} height={50} rx={8} {...line} fill={fill} />
      <path d="M 37 64 H 83 M 44 25 V 15 H 76 V 25" {...line} /><circle cx={44} cy={49} r={5} {...line} /><circle cx={64} cy={39} r={7} {...line} /><circle cx={79} cy={50} r={3} {...line} />
      <path d="M 50 76 V 93 M 70 76 V 93" {...line} /></>;
    case 'scPressureRelief': return <><path d="M 23 92 H 97 M 35 92 V 64 H 85 V 92 M 29 64 H 91 M 42 64 V 43 H 78 V 64 M 60 43 V 18 M 41 18 H 79 M 60 19 V 10 M 55 15 L 60 10 L 65 15" {...line} fill={fill} />
      <path d="M 60 29 L 48 32 L 72 37 L 48 42 M 83 25 L 100 14 M 90 37 H 108 M 28 25 L 12 14" {...line} /></>;
    case 'scCoolingGroup': return <><rect x={11} y={22} width={98} height={70} rx={5} {...line} fill={fill} />
      {[23,33,43,77,87,97].map(x => <path key={x} d={`M ${x} 29 V 83`} {...line} />)}
      <circle cx={60} cy={56} r={19} {...line} fill={fill} /><path d="M 60 56 C 43 45 53 29 60 41 V 56 C 77 45 88 62 73 62 L 60 56 C 60 75 40 72 48 62 Z" {...line} />
      <path d="M 23 14 H 97 M 23 100 H 97" {...line} /></>;
    case 'scDgaMonitor': return <><rect x={12} y={23} width={73} height={73} rx={5} {...line} fill={fill} /><path d="M 21 75 V 34 H 75 M 22 70 L 31 69 L 36 41 L 41 68 L 48 65 L 54 51 L 59 65 L 72 63 M 21 85 H 75 M 86 56 H 96 V 31 M 91 31 H 108 V 81 Q 100 94 91 81 Z" {...line} />
      <circle cx={100} cy={62} r={3} {...line} /><circle cx={98} cy={74} r={4} {...line} /><path d="M 33 23 V 12 H 63 V 23" {...line} /></>;
    case 'scPartialDischarge': return <><circle cx={60} cy={49} r={34} {...line} fill={fill} /><path d="M 23 49 H 37 L 43 43 L 48 61 L 54 29 L 60 64 L 66 39 L 72 55 L 78 49 H 97 M 39 84 V 96 H 82 M 51 91 H 73" {...line} /></>;
    case 'scBushingMonitor': return <><path d="M 47 9 H 63 V 21 M 39 25 H 72 M 39 35 H 72 M 39 45 H 72 M 39 55 H 72 M 46 21 V 64 H 66 V 21 M 32 65 H 80 V 77 H 32 Z M 43 77 V 100 M 67 77 V 100" {...line} fill={fill} />
      <circle cx={84} cy={79} r={16} {...line} fill={fill} /><path d="M 73 79 H 81 L 85 70 L 89 87 L 94 79 M 100 79 H 109" {...line} /></>;
    case 'scCoreGroundMonitor': return <><rect x={20} y={14} width={57} height={58} rx={2} {...line} fill={fill} /><rect x={31} y={25} width={35} height={36} {...line} />
      <path d="M 47 16 V 23 M 47 61 V 83 H 94 V 94 M 80 94 H 108 M 85 100 H 103" {...line} />
      <circle cx={72} cy={83} r={11} {...line} fill={fill} /><path d="M 65 86 L 72 76 L 79 86 M 68 82 H 76" {...line} /></>;
    case 'scSurgeCounter': return <><path d="M 58 4 V 21 M 43 23 H 73 M 43 31 H 73 M 43 39 H 73 M 48 21 V 45 H 68 V 21 M 58 45 V 54 M 58 88 V 96 M 44 96 H 72 M 49 102 H 67" {...line} />
      <rect x={28} y={54} width={60} height={34} rx={4} {...line} fill={fill} />
      {[39,53,67].map(x => <rect key={x} x={x} y={63} width={9} height={16} rx={1} {...line} />)}<path d="M 96 17 L 84 33 H 95 L 85 47" {...line} /></>;
    default: return null;
  }
}
