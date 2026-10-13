import React from 'react';
import { IsoBox, IsoCylinder, Bushing, GroundShadow, Vent, Plate } from './Primitives.jsx';
import { materialPalette } from './materials.mjs';

// All illustrations are original SVG geometry in the shared 240 × 200 view box.
// Material colours describe metal, porcelain and copper, never the electrical state.
function Deck({ palette, x = 43, y = 164, width = 142, depth = 24, bodyColour = false }) {
  return <IsoBox x={x} y={y} width={width} height={9} depth={depth} palette={bodyColour ? palette : materialPalette(palette, 'frame')} />;
}
function Foot({ x, y = 173, palette }) {
  const frame = materialPalette(palette, 'frame');
  return <g stroke={frame.line} strokeWidth="1.2"><path vectorEffect="non-scaling-stroke" d={`M${x} ${y - 16}h9v16h-9z`} fill={frame.side}/><path vectorEffect="non-scaling-stroke" d={`M${x - 7} ${y}h25l8 -5h-25z`} fill={frame.top}/></g>;
}
function HorizontalTank({ x, y, width, height, palette, fill }) {
  const ry = height / 2;
  return <g stroke={palette.line} strokeWidth="1.5"><path vectorEffect="non-scaling-stroke" d={`M${x + 8} ${y}H${x + width - 8}Q${x + width} ${y} ${x + width} ${y + ry}Q${x + width} ${y + height} ${x + width - 8} ${y + height}H${x + 8}Q${x} ${y + height} ${x} ${y + ry}Q${x} ${y} ${x + 8} ${y}Z`} fill={fill || palette.front}/><ellipse vectorEffect="non-scaling-stroke" cx={x + width - 8} cy={y + ry} rx="8" ry={ry} fill={palette.side}/><path vectorEffect="non-scaling-stroke" d={`M${x + 12} ${y + 4}H${x + width - 18}`} opacity=".65" stroke={palette.top}/></g>;
}
function Radiator({ x, y, width, height, palette, count = 9 }) {
  palette = materialPalette(palette, 'frame');
  const step = width / count;
  return <g stroke={palette.line} strokeWidth="1"><path vectorEffect="non-scaling-stroke" d={`M${x} ${y}l7 -5h${width}v${height}l-7 5H${x}Z`} fill={palette.side}/><rect vectorEffect="non-scaling-stroke" x={x} y={y} width={width} height={height} fill={palette.front}/>{Array.from({length: count}, (_, i) => <g key={i}><path vectorEffect="non-scaling-stroke" d={`M${x + 2 + i * step} ${y + 3}v${height - 6}`} stroke={palette.line}/><path vectorEffect="non-scaling-stroke" d={`M${x + 3.5 + i * step} ${y + 3}v${height - 6}`} stroke={palette.top}/></g>)}<path vectorEffect="non-scaling-stroke" d={`M${x} ${y + 7}h${width}M${x} ${y + height - 7}h${width}`} stroke={palette.dark}/></g>;
}
function Terminal({ x, y, palette, horizontal = false }) {
  palette = materialPalette(palette, 'copper');
  return <g stroke={palette.line} strokeWidth="1.4" fill={palette.top}>{horizontal ? <path vectorEffect="non-scaling-stroke" d={`M${x - 9} ${y - 3}h18v6h-18z`}/> : <path vectorEffect="non-scaling-stroke" d={`M${x - 5} ${y - 5}h10v5h-10z`}/>}<circle vectorEffect="non-scaling-stroke" cx={x} cy={y - (horizontal ? 0 : 2.5)} r="1.5" fill={palette.dark}/></g>;
}
function Frame({ palette }) {
  palette = materialPalette(palette, 'frame');
  return <g stroke={palette.line} strokeWidth="1.5" fill={palette.side}><path vectorEffect="non-scaling-stroke" d="M49 163v-43h8v43M180 163v-43h8v43"/><path vectorEffect="non-scaling-stroke" d="M51 154l131 -27M55 129l126 25" fill="none"/><path vectorEffect="non-scaling-stroke" d="M45 121h145l20 -11H65z" fill={palette.top}/></g>;
}

function PowerTransformer({ palette }) {
  const frame = materialPalette(palette, 'frame');
  const panel = materialPalette(palette, 'panel');
  const glass = materialPalette(palette, 'glass');
  return <g><GroundShadow/><Foot x={57} palette={palette}/><Foot x={163} palette={palette}/><Deck palette={palette} x={36} y={166} width={150} depth={26}/><Radiator x={170} y={101} width={27} height={57} palette={palette}/><IsoBox x={54} y={85} width={113} height={77} depth={26} palette={palette}/><Radiator x={40} y={104} width={28} height={55} palette={palette}/><Radiator x={77} y={111} width={77} height={43} count={15} palette={palette}/><path vectorEffect="non-scaling-stroke" d="M67 83v-12M158 75v-10" fill="none" stroke={frame.side} strokeWidth="2.5"/><HorizontalTank x={63} y={59} width={108} height={21} palette={palette}/><circle vectorEffect="non-scaling-stroke" cx="77" cy="69" r="5" fill={glass.top} stroke={glass.line} strokeWidth="1.2"/><path vectorEffect="non-scaling-stroke" d="M77 65v8M74 69h6" stroke={palette.dark}/>{[86, 120, 153].map(x => <g key={x}><Bushing x={x} y={20} height={42} width={15} ribs={6} palette={palette}/><Terminal x={x} y={20} palette={palette}/></g>)}<path vectorEffect="non-scaling-stroke" d="M172 123h12v22h-12z" fill={panel.side} stroke={panel.line}/><circle vectorEffect="non-scaling-stroke" cx="178" cy="134" r="7" fill={glass.front} stroke={glass.line}/><path vectorEffect="non-scaling-stroke" d="M174 134h8M178 130v8" stroke={glass.top}/><Plate x={92} y={94} width={40} height={12} text="TR" palette={materialPalette(palette, 'panel')}/></g>;
}
function DryTransformer({ palette }) {
  const frame = materialPalette(palette, 'frame');
  const copper = materialPalette(palette, 'copper');
  return <g><GroundShadow/><Deck palette={palette} bodyColour/><g stroke={palette.line} strokeWidth="2" fill={palette.side}><path vectorEffect="non-scaling-stroke" d="M58 163V52h9v111M181 163V37h9v126"/><path vectorEffect="non-scaling-stroke" d="M59 54h122l17 -13H77z" fill={palette.top}/><path vectorEffect="non-scaling-stroke" d="M68 156h110l18 -12H86z" fill={palette.top}/></g>{[155, 118, 81].map((x, i) => <g key={x}><IsoCylinder cx={x} cy={80 - i * 2} width={32} height={70} palette={copper}/>{Array.from({length: 12}, (_, rib) => <path vectorEffect="non-scaling-stroke" key={rib} d={`M${x - 15} ${89 - i * 2 + rib * 4.7}q15 8 30 0`} fill="none" stroke={rib % 2 ? copper.top : copper.side} strokeWidth="1.1"/>)}<Bushing x={x} y={55 - i * 2} width={12} height={23} ribs={3} palette={palette}/><Terminal x={x} y={55 - i * 2} palette={palette}/></g>)}<path vectorEffect="non-scaling-stroke" d="M67 151h118M67 157h118" stroke={frame.side} strokeWidth="4"/><path vectorEffect="non-scaling-stroke" d="M69 59h109M72 67h107" stroke={frame.front} strokeWidth="3"/><Plate x={109} y={162} width={36} height={10} text="DRY" palette={materialPalette(palette, 'panel')}/></g>;
}
function StationTransformer({ palette }) {
  const panel = materialPalette(palette, 'panel');
  const frame = materialPalette(palette, 'frame');
  return <g><GroundShadow rx={71}/><Foot x={80} palette={palette}/><Foot x={145} palette={palette}/><Deck palette={palette} x={67} width={100} depth={24}/><IsoBox x={76} y={94} width={84} height={66} depth={22} palette={palette}/><Radiator x={73} y={108} width={32} height={46} palette={palette}/><Radiator x={132} y={110} width={25} height={43} palette={palette}/><IsoCylinder cx={180} cy={93} width={24} height={45} palette={panel}/><path vectorEffect="non-scaling-stroke" d="M159 111h9M168 105v15M161 141h17v-5" fill="none" stroke={frame.side} strokeWidth="2.5"/>{[92, 119, 146].map(x => <g key={x}><Bushing x={x} y={51} height={39} width={13} ribs={5} palette={palette}/><Terminal x={x} y={51} palette={palette}/></g>)}<Plate x={107} y={105} width={23} height={14} text="ST" palette={materialPalette(palette, 'panel')}/></g>;
}
function CircuitBreaker({ palette }) {
  const frame = materialPalette(palette, 'frame');
  const panel = materialPalette(palette, 'panel');
  const copper = materialPalette(palette, 'copper');
  return <g><GroundShadow/><Foot x={65} palette={palette}/><Foot x={173} palette={palette}/><Deck palette={palette} x={44} width={145} depth={23}/><path vectorEffect="non-scaling-stroke" d="M72 159v-31M171 150v-32" stroke={frame.side} strokeWidth="7"/><HorizontalTank x={54} y={111} width={143} height={27} palette={palette}/>{[79, 124, 169].map(x => <g key={x}><Bushing x={x} y={35} height={75} width={22} ribs={11} palette={palette}/><Terminal x={x} y={35} palette={palette} horizontal/></g>)}<IsoBox x={39} y={137} width={35} height={33} depth={11} palette={palette}/><path vectorEffect="non-scaling-stroke" d="M44 143h24" stroke={panel.front} strokeWidth="3"/><Vent x={44} y={149} width={24} rows={3} spacing={4} palette={panel}/><Plate x={92} y={120} width={42} height={11} text="SF6" palette={materialPalette(palette, 'panel')}/><path vectorEffect="non-scaling-stroke" d="M66 131v7M111 136v21h30" stroke={copper.side} strokeWidth="2" fill="none"/></g>;
}
function Disconnector({ palette, contactState }) {
  const frame = materialPalette(palette, 'frame');
  const copper = materialPalette(palette, 'copper');
  const panel = materialPalette(palette, 'panel');
  const closed = contactState === 'closed';
  const showBlade = closed || contactState === 'open' || contactState === 'static';
  return <g><GroundShadow/><Deck palette={palette} x={40} width={155} depth={23}/><Frame palette={palette}/>{[70, 169].map(x => <g key={x}><Bushing x={x} y={78} height={41} width={20} ribs={7} palette={palette}/><Terminal x={x} y={77} palette={palette}/></g>)}<path vectorEffect="non-scaling-stroke" d="M61 76h18M160 76h20" stroke={copper.side} strokeWidth="4"/>{showBlade && <g data-iso-blade="true" stroke={copper.line} strokeWidth="1.2" fill={copper.front}><path vectorEffect="non-scaling-stroke" d={closed ? 'M73 72h95v7H73z' : 'M73 76l45 -59l6 5l-45 59z'}/><circle vectorEffect="non-scaling-stroke" cx="74" cy="76" r="5" fill={copper.side}/></g>}<path vectorEffect="non-scaling-stroke" d="M74 116v21l44 14h39" fill="none" stroke={frame.side} strokeWidth="2.5"/><IsoBox x={143} y={137} width={27} height={24} depth={10} palette={palette}/><path vectorEffect="non-scaling-stroke" d="M147 155h19" stroke={panel.front} strokeWidth="3"/><Plate x={144} y={141} width={24} height={10} text="DS" palette={materialPalette(palette, 'panel')}/></g>;
}
function EarthingSwitch({ palette, contactState }) {
  const frame = materialPalette(palette, 'frame');
  const copper = materialPalette(palette, 'copper');
  const panel = materialPalette(palette, 'panel');
  const closed = contactState === 'closed';
  const showBlade = closed || contactState === 'open' || contactState === 'static';
  return <g><GroundShadow rx={82}/><Deck palette={palette} x={59} width={115} depth={22}/><Bushing x={142} y={37} height={84} width={25} ribs={12} palette={palette}/><Terminal x={142} y={36} palette={palette} horizontal/><path vectorEffect="non-scaling-stroke" d="M91 152v-35h9v35M98 151h54M148 147v-27" fill="none" stroke={frame.side} strokeWidth="3.5"/>{showBlade && <path data-iso-blade="true" vectorEffect="non-scaling-stroke" d={closed ? 'M99 121l40 -83l6 3l-40 83z' : 'M99 121l-35 -34l-5 5l35 35z'} fill={copper.front} stroke={copper.line} strokeWidth="1.2"/>}<circle vectorEffect="non-scaling-stroke" cx="99" cy="122" r="5" fill={copper.side}/><path vectorEffect="non-scaling-stroke" d="M89 154h31M94 160h21M99 166h11" stroke={copper.side} strokeWidth="2"/><IsoBox x={152} y={139} width={24} height={21} depth={8} palette={palette}/><path vectorEffect="non-scaling-stroke" d="M156 154h16" stroke={panel.front} strokeWidth="3"/><Plate x={153} y={141} width={22} height={10} text="ES" palette={materialPalette(palette, 'panel')}/></g>;
}
function CurrentTransformer({ palette }) {
  const frame = materialPalette(palette, 'frame');
  const copper = materialPalette(palette, 'copper');
  return <g><GroundShadow rx={68}/><Deck palette={palette} x={70} width={86} depth={23}/><IsoBox x={87} y={140} width={49} height={22} depth={15} palette={palette}/><path vectorEffect="non-scaling-stroke" d="M92 143h39" stroke={frame.front} strokeWidth="3"/><Bushing x={119} y={73} height={64} width={32} ribs={10} palette={palette}/><HorizontalTank x={80} y={42} width={82} height={35} palette={palette}/><Terminal x={76} y={59} palette={palette} horizontal/><Terminal x={169} y={59} palette={palette} horizontal/><path vectorEffect="non-scaling-stroke" d="M72 59h14M153 59h20" stroke={copper.side} strokeWidth="3.5"/><Plate x={101} y={50} width={29} height={16} text="CT" palette={materialPalette(palette, 'panel')}/><Vent x={95} y={148} width={31} rows={2} spacing={5} palette={frame}/><path vectorEffect="non-scaling-stroke" d="M135 154h14v11" stroke={frame.side} strokeWidth="1.8" fill="none"/></g>;
}
function VoltageTransformer({ palette }) {
  const glass = materialPalette(palette, 'glass');
  const frame = materialPalette(palette, 'frame');
  return <g><GroundShadow rx={70}/><Deck palette={palette} x={69} width={87} depth={24}/><IsoBox x={79} y={124} width={71} height={39} depth={20} palette={palette}/><Bushing x={121} y={41} height={78} width={32} ribs={11} palette={palette}/><Terminal x={121} y={40} palette={palette} horizontal/><Plate x={94} y={136} width={34} height={16} text="PT" palette={materialPalette(palette, 'panel')}/><Vent x={151} y={125} width={12} rows={5} spacing={5} palette={frame}/><circle vectorEffect="non-scaling-stroke" cx="141" cy="146" r="3" fill={glass.front} stroke={glass.line}/></g>;
}
function Cvt({ palette }) {
  const frame = materialPalette(palette, 'frame');
  const glass = materialPalette(palette, 'glass');
  return <g><GroundShadow rx={76}/><Deck palette={palette} x={67} width={102} depth={25}/><IsoBox x={75} y={137} width={83} height={27} depth={23} palette={palette}/><Bushing x={126} y={22} height={109} width={33} ribs={16} palette={palette}/><path vectorEffect="non-scaling-stroke" d="M108 75h36M108 103h36" stroke={frame.side} strokeWidth="2.5"/><Terminal x={126} y={21} palette={palette} horizontal/><Plate x={92} y={145} width={40} height={12} text="CVT" palette={materialPalette(palette, 'panel')}/><path vectorEffect="non-scaling-stroke" d="M166 138v19h10" fill="none" stroke={frame.side} strokeWidth="1.8"/><circle vectorEffect="non-scaling-stroke" cx="171" cy="145" r="3" fill={glass.front} stroke={glass.line}/></g>;
}
function SurgeArrester({ palette }) {
  const frame = materialPalette(palette, 'frame');
  const copper = materialPalette(palette, 'copper');
  const glass = materialPalette(palette, 'glass');
  return <g><GroundShadow rx={58}/><Deck palette={palette} x={86} width={56} depth={18} bodyColour/><Bushing x={124} y={29} height={125} width={24} ribs={18} palette={palette}/><Terminal x={124} y={28} palette={palette} horizontal/><path vectorEffect="non-scaling-stroke" d="M113 149h23v12h-23z" fill={frame.front} stroke={frame.line}/><path vectorEffect="non-scaling-stroke" d="M136 151h19v20h-12" stroke={copper.side} strokeWidth="1.8" fill="none"/><circle vectorEffect="non-scaling-stroke" cx="155" cy="159" r="6" fill={glass.front} stroke={glass.line}/><path vectorEffect="non-scaling-stroke" d="M152 159h6M155 156v6M138 176h19M142 181h11M146 186h3" stroke={frame.side} strokeWidth="1.5"/></g>;
}
function Insulator({ palette }) {
  const frame = materialPalette(palette, 'frame');
  const copper = materialPalette(palette, 'copper');
  return <g><GroundShadow rx={63}/><Deck palette={palette} x={75} width={77} depth={23} bodyColour/><Bushing x={122} y={58} height={94} width={39} ribs={12} palette={palette}/><path vectorEffect="non-scaling-stroke" d="M101 153h42v10h-42zM102 54h40v7h-40z" fill={frame.front} stroke={frame.line} strokeWidth="1.2"/><path vectorEffect="non-scaling-stroke" d="M122 54V40M110 40h24" stroke={copper.side} strokeWidth="3.5"/><circle vectorEffect="non-scaling-stroke" cx="108" cy="158" r="2" fill={frame.side}/><circle vectorEffect="non-scaling-stroke" cx="138" cy="158" r="2" fill={frame.side}/></g>;
}
function CapacitorBank({ palette }) {
  const frame = materialPalette(palette, 'frame');
  const copper = materialPalette(palette, 'copper');
  return <g><GroundShadow/><Deck palette={palette} x={34} width={156} depth={25}/><g stroke={frame.side} strokeWidth="2" fill="none"><path vectorEffect="non-scaling-stroke" d="M46 164V74M172 164V74M69 147V57M196 147V57M45 76h127l24 -18H70M45 119h128l23 -16H69M45 160h128l23 -16H69"/><path vectorEffect="non-scaling-stroke" d="M49 76l122 84M48 160l124 -84" opacity=".45"/></g>{[0, 1].map(row => [0, 1, 2].map(column => <g key={`${row}-${column}`}><IsoBox x={56 + column * 38} y={86 + row * 42} width={25} height={29} depth={9} palette={palette}/><Bushing x={63 + column * 38} y={75 + row * 42} width={6} height={10} ribs={2} palette={palette}/><Bushing x={76 + column * 38} y={75 + row * 42} width={6} height={10} ribs={2} palette={palette}/><path vectorEffect="non-scaling-stroke" d={`M${62 + column * 38} ${94 + row * 42}h13M${62 + column * 38} ${99 + row * 42}h13`} stroke={frame.side}/></g>))}<path vectorEffect="non-scaling-stroke" d="M64 75h89M64 117h89M113 73V35h39" stroke={copper.side} strokeWidth="2" fill="none"/><Terminal x={155} y={35} palette={palette} horizontal/></g>;
}
function Reactor({ palette }) {
  const copper = materialPalette(palette, 'copper');
  const frame = materialPalette(palette, 'frame');
  return <g><GroundShadow/><Deck palette={palette} x={44} width={141} depth={25} bodyColour/>{[158, 119, 80].map((x, index) => <g key={x}><Bushing x={x} y={146 - index * 2} height={15} width={17} ribs={3} palette={palette}/><IsoCylinder cx={x} cy={72 - index * 3} width={40} height={77} palette={copper}/>{Array.from({length: 16}, (_, rib) => <path vectorEffect="non-scaling-stroke" key={rib} d={`M${x - 19} ${81 - index * 3 + rib * 3.8}q19 9 38 0`} stroke={rib % 2 ? copper.top : copper.side} strokeWidth="1.2" fill="none"/>)}<ellipse vectorEffect="non-scaling-stroke" cx={x} cy={72 - index * 3} rx="13" ry="4.5" fill={frame.side} stroke={frame.line}/><path vectorEffect="non-scaling-stroke" d={`M${x - 2} ${70 - index * 3}v-20h16`} stroke={copper.top} strokeWidth="3.5" fill="none"/><Terminal x={x + 14} y={50 - index * 3} palette={palette} horizontal/></g>)}</g>;
}
function ArcSuppressionCoil({ palette }) {
  const frame = materialPalette(palette, 'frame');
  const panel = materialPalette(palette, 'panel');
  const glass = materialPalette(palette, 'glass');
  return <g><GroundShadow rx={78}/><Deck palette={palette} x={62} width={110} depth={23} bodyColour/><IsoCylinder cx={119} cy={86} width={88} height={77} palette={palette}/>{[81, 87, 93, 99, 105, 111, 117, 123, 129, 135, 141, 147].map(x => <path vectorEffect="non-scaling-stroke" key={x} d={`M${x} 103v47`} stroke={frame.side} strokeWidth="1.1"/>)}<ellipse vectorEffect="non-scaling-stroke" cx="119" cy="87" rx="40" ry="12" fill={palette.top} stroke={palette.line}/><Bushing x={101} y={34} height={48} width={18} ribs={7} palette={palette}/><Terminal x={101} y={34} palette={palette}/><Bushing x={138} y={51} height={32} width={14} ribs={5} palette={palette}/><Terminal x={138} y={51} palette={palette}/><IsoBox x={166} y={112} width={23} height={43} depth={10} palette={panel}/><path vectorEffect="non-scaling-stroke" d="M157 132h9M157 151h9" stroke={frame.side} strokeWidth="2.5"/><Plate x={105} y={111} width={28} height={19} text="ASC" palette={materialPalette(palette, 'panel')}/><circle vectorEffect="non-scaling-stroke" cx="177" cy="124" r="5" fill={glass.front} stroke={glass.line}/><path vectorEffect="non-scaling-stroke" d="M174 124h6" stroke={glass.top}/></g>;
}
function GisBay({ palette }) {
  const frame = materialPalette(palette, 'frame');
  const panel = materialPalette(palette, 'panel');
  const glass = materialPalette(palette, 'glass');
  return <g><GroundShadow/><Deck palette={palette} x={30} width={166} depth={25} bodyColour/><IsoCylinder cx={166} cy={65} width={34} height={84} palette={palette}/><IsoCylinder cx={112} cy={78} width={43} height={79} palette={palette}/><IsoCylinder cx={61} cy={102} width={34} height={54} palette={palette}/><HorizontalTank x={48} y={94} width={142} height={28} palette={palette}/>{[74, 126, 171].map(x => <g key={x} stroke={palette.line} strokeWidth="1.4"><ellipse vectorEffect="non-scaling-stroke" cx={x} cy="108" rx="4" ry="14" fill={frame.front}/><path vectorEffect="non-scaling-stroke" d={`M${x - 4} 98h8M${x - 4} 117h8`} stroke={palette.top}/></g>)}<path vectorEffect="non-scaling-stroke" d="M166 64V37h32" stroke={frame.side} strokeWidth="17" fill="none"/><path vectorEffect="non-scaling-stroke" d="M166 63V37h32" stroke={frame.top} strokeWidth="10" fill="none"/><ellipse vectorEffect="non-scaling-stroke" cx="200" cy="37" rx="5" ry="9" fill={palette.front} stroke={palette.line}/><Bushing x={113} y={27} height={46} width={18} ribs={7} palette={palette}/><IsoBox x={37} y={136} width={31} height={29} depth={13} palette={panel}/><Plate x={81} y={139} width={43} height={13} text="GIS" palette={materialPalette(palette, 'panel')}/><path vectorEffect="non-scaling-stroke" d="M190 111h15v23" stroke={frame.side} strokeWidth="2" fill="none"/><circle vectorEffect="non-scaling-stroke" cx="205" cy="133" r="4" fill={glass.front} stroke={glass.line}/></g>;
}
function BusDuct({ palette }) {
  const frame = materialPalette(palette, 'frame');
  const accent = materialPalette(palette, 'accent');
  return <g><GroundShadow/><Foot x={70} palette={palette}/><Foot x={174} palette={palette}/><path vectorEffect="non-scaling-stroke" d="M72 159v-38M179 148v-40" stroke={frame.side} strokeWidth="6"/><IsoBox x={36} y={94} width={151} height={34} depth={29} palette={palette}/><IsoBox x={154} y={63} width={31} height={35} depth={29} palette={palette}/><g fill="none" stroke={frame.side} strokeWidth="1.2"><path vectorEffect="non-scaling-stroke" d="M71 94v34l29 -29V65M120 94v34l29 -29V65M156 94v34l29 -29V65"/><path vectorEffect="non-scaling-stroke" d="M159 75h22M159 81h22M159 87h22"/></g><path vectorEffect="non-scaling-stroke" d="M43 102h137M43 118h137" stroke={accent.front} strokeWidth="2.3"/>{[56, 106, 167].map(x => <g key={x}><circle vectorEffect="non-scaling-stroke" cx={x} cy="98" r="1.5" fill={frame.side}/><circle vectorEffect="non-scaling-stroke" cx={x} cy="124" r="1.5" fill={frame.side}/></g>)}<Plate x={80} y={104} width={42} height={13} text="BUS" palette={materialPalette(palette, 'panel')}/></g>;
}

const primaryComponents = {
  isoPowerTransformer: PowerTransformer,
  isoDryTransformer: DryTransformer,
  isoStationTransformer: StationTransformer,
  isoCircuitBreaker: CircuitBreaker,
  isoDisconnector: Disconnector,
  isoEarthingSwitch: EarthingSwitch,
  isoCurrentTransformer: CurrentTransformer,
  isoVoltageTransformer: VoltageTransformer,
  isoCvt: Cvt,
  isoSurgeArrester: SurgeArrester,
  isoInsulator: Insulator,
  isoCapacitorBank: CapacitorBank,
  isoReactor: Reactor,
  isoArcSuppressionCoil: ArcSuppressionCoil,
  isoGisBay: GisBay,
  isoBusDuct: BusDuct
};
export function PrimaryDevices({ kind, palette, contactState = 'static' }) {
  const Component = Object.hasOwn(primaryComponents, kind) ? primaryComponents[kind] : null;
  return Component ? <Component palette={palette} contactState={contactState}/> : null;
}
