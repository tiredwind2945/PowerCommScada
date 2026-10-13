import React from 'react';
import {IsoBox, IsoCylinder, GroundShadow, Vent, Plate} from './Primitives.jsx';
import {materialPalette} from './materials.mjs';

// Fixed-view equipment illustrations. Material colours identify physical parts;
// lamps, displays and windows remain passive until the scene supplies real data.
function Handle({x, y, palette, height = 16}) {
  const frame = materialPalette(palette, 'frame');
  return <g stroke={frame.line} strokeWidth="1"><rect x={x} y={y} width="4" height={height} rx="2" fill={frame.front}/><path d={`M${x + 1.5} ${y + 3}v${height - 6}`} stroke={frame.top}/></g>;
}

function Lamps({x, y, count = 3, spacing = 9, palette}) {
  const frame = materialPalette(palette, 'frame');
  return <g>{Array.from({length: count}, (_, i) => <g key={i}><circle cx={x + i * spacing} cy={y} r="2.5" fill={frame.side}/><circle cx={x + i * spacing} cy={y} r="1.5" fill={frame.top}/></g>)}</g>;
}

function Display({x, y, width = 32, height = 16, palette}) {
  const glass = materialPalette(palette, 'glass');
  return <g data-iso-material="glass"><rect x={x} y={y} width={width} height={height} rx="3" fill={glass.side} stroke={glass.line}/><rect x={x + 2.5} y={y + 2.5} width={width - 5} height={height - 5} rx="1.5" fill={glass.front}/><path d={`M${x + 5} ${y + 4}h${Math.max(2, width - 14)}`} stroke={glass.top} strokeWidth="1" opacity=".5"/></g>;
}

function Cabinet({palette, children, label, width = 80, x = 72, y = 42, height = 130, depth = 25}) {
  const frame = materialPalette(palette, 'frame'), accent = materialPalette(palette, 'accent');
  return <g><GroundShadow/><IsoBox x={x - 5} y={y + height} width={width + 10} height={9} depth={depth} palette={frame}/><IsoBox x={x} y={y} width={width} height={height} depth={depth} palette={palette}/><rect x={x + 5} y={y + 6} width={width - 10} height={height - 12} rx="3" fill="none" stroke={palette.detail ?? palette.line} strokeWidth=".8"/><rect x={x + 6} y={y + 6} width="3" height={height - 12} rx="1.5" fill={accent.front}/>{label && <Plate x={x + 14} y={y + 11} width={width - 26} height={11} text={label} palette={frame}/>}<path d={`M${x + width + depth / 2} ${y + 19}v${height - 42}`} stroke={palette.detail ?? palette.line} strokeWidth=".7" opacity=".55"/>{children}</g>;
}

function Switchgear({palette}) {
  const accent = materialPalette(palette, 'accent'), panel = materialPalette(palette, 'panel'), frame = materialPalette(palette, 'frame');
  return <Cabinet palette={palette} label="HV"><rect x="81" y="70" width="54" height="34" rx="3" fill={accent.front} stroke={accent.line}/><Display x={87} y={76} width={31} height={15} palette={palette}/><Lamps x={91} y={98} palette={palette}/><path d="M80 109h65M80 147h65" stroke={palette.detail ?? palette.line}/><rect x="85" y="117" width="46" height="23" rx="3" fill={panel.front} stroke={panel.line}/><path d="M94 129h29m-28 -4v8m26 -8v8" stroke={frame.front} strokeWidth="2"/><circle cx="109" cy="154" r="3" fill={frame.front}/><Handle x={139} y={77} height={19} palette={palette}/><Handle x={139} y={121} height={14} palette={palette}/><Vent x={86} y={161} width={46} rows={2} spacing={4} palette={frame}/></Cabinet>;
}

function RingMainUnit({palette}) {
  const frame = materialPalette(palette, 'frame'), accent = materialPalette(palette, 'accent'), panel = materialPalette(palette, 'panel');
  return <g><GroundShadow/><IsoBox x={30} y={166} width={161} height={12} depth={24} palette={frame}/><IsoBox x={35} y={69} width={151} height={97} depth={24} palette={palette}/>{[40, 90, 140].map((x, i) => <g key={x}><rect x={x} y="76" width="40" height="81" rx="3" fill={i === 2 ? accent.front : panel.front} stroke={panel.line}/><Plate x={x + 3} y={80} width={34} height={10} text={['IN', 'OUT', 'CB'][i]} palette={frame}/><path d={`M${x + 20} 98v9m0 13v12m-9 0h18`} stroke={frame.front} strokeWidth="1.4"/><path d={`M${x + 20} 119l7 -11`} stroke={frame.front} strokeWidth="2.5"/><circle cx={x + 20} cy="108" r="2" fill={palette.top} stroke={frame.line}/><rect x={x + 6} y="140" width="28" height="11" rx="2" fill={frame.front}/><Handle x={x + 35} y={106} height={13} palette={palette}/></g>)}<path d="M44 64h135" stroke={accent.front} strokeWidth="2"/></g>;
}

function LowVoltageCabinet({palette}) {
  const panel = materialPalette(palette, 'panel'), accent = materialPalette(palette, 'accent'), frame = materialPalette(palette, 'frame');
  return <Cabinet palette={palette} label="LV"><Display x={84} y={72} width={45} height={17} palette={palette}/><Handle x={138} y={73} palette={palette}/>{[101, 121, 141].map(y => <g key={y}><rect x="83" y={y} width="51" height="15" rx="3" fill={panel.front} stroke={panel.line}/><rect x="83" y={y} width="4" height="15" rx="1.5" fill={accent.front}/><path d={`M92 ${y + 5}h12m-12 4h12`} stroke={panel.side} strokeWidth="1.2"/><rect x="115" y={y + 3} width="12" height="9" rx="2" fill={frame.front}/><circle cx="140" cy={y + 7.5} r="2" fill={frame.side}/></g>)}<Vent x={86} y={164} width={45} rows={2} spacing={3} palette={frame}/></Cabinet>;
}

function ProtectionPanel({palette}) {
  const frame = materialPalette(palette, 'frame'), accent = materialPalette(palette, 'accent');
  return <Cabinet palette={palette} label="RELAY">{[75, 113].map(y => <g key={y}><rect x="83" y={y} width="52" height="30" rx="3" fill={frame.front} stroke={frame.line}/><rect x="83" y={y} width="4" height="30" rx="1.5" fill={accent.front}/><Display x={90} y={y + 5} width={26} height={13} palette={palette}/><Lamps x={123} y={y + 9} count={2} spacing={7} palette={palette}/><path d={`M92 ${y + 24}h9m5 0h9m5 0h7`} stroke={frame.top} strokeWidth="1.5"/></g>)}<Handle x={140} y={105} height={22} palette={palette}/><rect x="87" y="151" width="44" height="10" rx="2" fill={accent.front}/><path d="M94 156h7m6 0h7m6 0h6" stroke={accent.top} strokeWidth="1.2"/></Cabinet>;
}

function ControlPanel({palette}) {
  const panel = materialPalette(palette, 'panel'), accent = materialPalette(palette, 'accent'), frame = materialPalette(palette, 'frame');
  return <Cabinet palette={palette} label="CONTROL"><rect x="82" y="71" width="53" height="91" rx="3" fill={panel.front} stroke={panel.line}/><Display x={87} y={77} width={43} height={24} palette={palette}/><path d="M92 113h33m-16 0v10m-6 0h12m-6 8v12m-17 0h33m-25 0v10m17 -10v10" fill="none" stroke={frame.front} strokeWidth="1.3"/><rect x="105" y="124" width="8" height="7" rx="1" fill={accent.front} stroke={accent.line}/><circle cx="100" cy="154" r="3" fill={frame.top} stroke={frame.line}/><circle cx="117" cy="154" r="3" fill={frame.top} stroke={frame.line}/><Handle x={140} y={106} height={20} palette={palette}/></Cabinet>;
}

function DcCharger({palette}) {
  const panel = materialPalette(palette, 'panel'), accent = materialPalette(palette, 'accent'), copper = materialPalette(palette, 'copper');
  return <Cabinet palette={palette} label="DC"><rect x="82" y="71" width="53" height="35" rx="3" fill={accent.front}/><Display x={87} y={77} width={42} height={17} palette={palette}/><Lamps x={90} y={101} count={4} spacing={10} palette={palette}/>{[115, 140].map(y => <g key={y}>{[84, 110].map(x => <g key={x}><rect x={x} y={y} width="22" height="20" rx="2.5" fill={panel.front} stroke={panel.line}/><path d={`M${x + 5} ${y + 6}h12m-12 4h12m-12 4h12`} stroke={panel.side} strokeWidth="1"/><rect x={x + 17} y={y + 3} width="2" height="14" rx="1" fill={copper.front}/></g>)}</g>)}<Handle x={140} y={116} height={22} palette={palette}/><path d="M89 165h42" stroke={panel.line}/></Cabinet>;
}

function BatteryBank({palette}) {
  const frame = materialPalette(palette, 'frame'), copper = materialPalette(palette, 'copper'), accent = materialPalette(palette, 'accent');
  return <g><GroundShadow/><path d="M41 62v108m118 -122v126m51 -113v99" stroke={frame.front} strokeWidth="5"/><path d="M39 86h122l49 -22M39 130h122l49 -22M39 172h122l49 -22" fill="none" stroke={frame.side} strokeWidth="5"/>{[78, 121].map(y => <g key={y}>{[46, 74, 102, 130].map(x => <g key={x}><IsoBox x={x} y={y} width={22} height={29} depth={13} palette={palette}/><path d={`M${x + 5} ${y - 2}v-4m11 -1v5`} stroke={copper.front} strokeWidth="3"/><path d={`M${x + 5} ${y + 5}h4m-2 -2v4m9 -2h4`} stroke={frame.top} strokeWidth="1"/><rect x={x + 4} y={y + 16} width="14" height="7" rx="1.5" fill={palette.front}/><path d={`M${x + 6} ${y + 19.5}h10`} stroke={accent.front} strokeWidth="1.3"/></g>)}</g>)}<path d="M51 70h22m6 -2h22m6 -2h22m6 -2h19M51 113h22m6 -2h22m6 -2h22m6 -2h19" stroke={copper.front} strokeWidth="2" fill="none"/><Plate x={176} y={121} width={25} height={13} text="DC" palette={frame}/></g>;
}

function Ups({palette}) {
  const frame = materialPalette(palette, 'frame'), accent = materialPalette(palette, 'accent'), panel = materialPalette(palette, 'panel');
  return <Cabinet palette={palette} label="UPS" width={86} x={68}><rect x="79" y="72" width="63" height="31" rx="3" fill={accent.front}/><Display x={85} y={78} width={32} height={17} palette={palette}/><Lamps x={128} y={82} count={2} spacing={8} palette={palette}/><path d="M125 94h12" stroke={accent.top} strokeWidth="1.5"/><rect x="80" y="110" width="60" height="48" rx="3" fill={panel.front} stroke={panel.line}/><Vent x={86} y={118} width={48} rows={6} spacing={6} palette={frame}/><Handle x={146} y={117} height={20} palette={palette}/><path d="M81 164h60" stroke={frame.line}/></Cabinet>;
}

function CommunicationCabinet({palette}) {
  const frame = materialPalette(palette, 'frame'), panel = materialPalette(palette, 'panel'), copper = materialPalette(palette, 'copper'), accent = materialPalette(palette, 'accent');
  return <Cabinet palette={palette} label="NET"><rect x="83" y="73" width="51" height="88" rx="3" fill={frame.front} stroke={frame.line}/><path d="M88 78v76m41 -76v76" stroke={frame.side} strokeWidth="1.5"/>{[81, 99, 117, 137].map((y, i) => <g key={y}><rect x="91" y={y} width="34" height={i === 3 ? 16 : 12} rx="2" fill={i === 3 ? accent.front : panel.front}/>{[95, 102, 109, 116].map(x => <rect key={x} x={x} y={y + 4} width="4" height="3" rx=".6" fill={frame.side}/>)}{i < 3 && <path d={`M122 ${y + 4}v4`} stroke={copper.front} strokeWidth="1.5"/>}</g>)}<path d="M125 95c10 0 10 22 0 22m0 15c8 0 8 19 0 19" stroke={accent.front} strokeWidth="1.8" fill="none"/><Handle x={140} y={112} height={19} palette={palette}/></Cabinet>;
}

function CoolingFan({palette}) {
  const frame = materialPalette(palette, 'frame'), accent = materialPalette(palette, 'accent'), concrete = materialPalette(palette, 'concrete');
  return <g><GroundShadow/><IsoBox x={66} y={165} width={101} height={13} depth={25} palette={concrete}/><path d="M79 142v22m64 -22v22" stroke={frame.front} strokeWidth="7"/><IsoCylinder cx={113} cy={73} width={116} height={74} palette={palette}/><ellipse cx="113" cy="115" rx="56" ry="49" fill={frame.front} stroke={frame.line} strokeWidth="1.2"/><ellipse cx="113" cy="115" rx="47" ry="42" fill={frame.side}/><path d="M111 112c-31 -34 -47 -17 -28 -1 8 7 14 11 28 1Zm6 1c40 -12 43 14 20 18 -10 2 -17 0 -20 -18Zm-3 8c-3 44 -28 37 -23 15 2 -10 8 -15 23 -15Z" fill={accent.front} stroke={accent.line}/><circle cx="113" cy="116" r="10" fill={palette.top} stroke={frame.line}/><ellipse cx="113" cy="115" rx="49" ry="44" fill="none" stroke={frame.top}/><ellipse cx="113" cy="115" rx="33" ry="30" fill="none" stroke={frame.top} opacity=".55"/><path d="M64 115h98m-49 -43v86m-34 -74l69 63m-69 0l69 -63" stroke={frame.top} strokeWidth=".8" opacity=".55"/></g>;
}

function WaterPump({palette}) {
  const frame = materialPalette(palette, 'frame'), accent = materialPalette(palette, 'accent'), concrete = materialPalette(palette, 'concrete');
  return <g><GroundShadow/><IsoBox x={34} y={165} width={166} height={13} depth={25} palette={concrete}/><IsoBox x={62} y={150} width={57} height={13} depth={18} palette={frame}/><IsoCylinder cx={89} cy={116} width={71} height={31} palette={palette}/><ellipse cx="55" cy="132" rx="10" ry="16" fill={frame.front} stroke={frame.line}/><path d="M61 125h58m-58 6h58m-58 6h58" stroke={palette.detail ?? palette.line} strokeWidth="1.4"/><IsoBox x={75} y={94} width={26} height={15} depth={12} palette={frame}/><path d="M124 136c0 -25 37 -33 54 -15 19 21 1 46 -24 43 -20 -2 -28 -13 -30 -28Z" fill={accent.front} stroke={accent.line} strokeWidth="1.2"/><circle cx="155" cy="139" r="17" fill={accent.side} stroke={accent.line}/><circle cx="155" cy="139" r="7" fill={frame.front}/><path d="M163 111V75h22v44" fill={accent.front} stroke={accent.line} strokeWidth="1.2"/><ellipse cx="174" cy="76" rx="15" ry="6" fill={frame.top} stroke={frame.line}/><ellipse cx="174" cy="76" rx="8" ry="3" fill={frame.front}/><path d="M179 140h28v18h-38" fill={accent.side} stroke={accent.line}/><ellipse cx="205" cy="149" rx="5" ry="12" fill={frame.top} stroke={frame.line}/><path d="M67 157v6m42 -11v10m34 -1v6m28 -5v5" stroke={frame.front} strokeWidth="4"/></g>;
}

function AirConditioner({palette}) {
  const frame = materialPalette(palette, 'frame'), accent = materialPalette(palette, 'accent'), panel = materialPalette(palette, 'panel');
  return <g><GroundShadow/><IsoBox x={53} y={69} width={115} height={103} depth={30} palette={palette}/><Plate x={64} y={78} width={48} height={11} text="AC" palette={frame}/><rect x="141" y="102" width="22" height="61" rx="3" fill={panel.front}/><circle cx="102" cy="133" r="30" fill={frame.front} stroke={frame.line}/><circle cx="102" cy="133" r="23" fill={frame.side}/><path d="M99 130c-17 -27 -34 -12 -14 -1l14 1Zm7 0c30 -2 27 20 8 11l-8 -11Zm-4 7c-8 30 -26 16 -10 4l10 -4Z" fill={accent.front} stroke={accent.line}/><circle cx="102" cy="133" r="5" fill={palette.top}/><circle cx="102" cy="133" r="25" fill="none" stroke={frame.top}/><path d="M72 133h60m-30 -30v60m-22 -52l44 44m-44 0l44 -44" stroke={frame.top} strokeWidth=".8" opacity=".65"/><Vent x={146} y={111} width={12} rows={7} spacing={6} palette={frame}/><path d="M58 173v6m104 -6v6" stroke={frame.front} strokeWidth="6"/><path d="M191 99v54l-9 4m9 -7l9 -4" fill="none" stroke={accent.side} strokeWidth="3"/></g>;
}

function DieselGenerator({palette}) {
  const frame = materialPalette(palette, 'frame'), panel = materialPalette(palette, 'panel'), accent = materialPalette(palette, 'accent');
  return <g><GroundShadow/><IsoBox x={28} y={163} width={169} height={15} depth={29} palette={frame}/><IsoBox x={38} y={66} width={146} height={96} depth={30} palette={palette}/><rect x="44" y="77" width="46" height="76" rx="3" fill={panel.front} stroke={panel.line}/><Vent x={50} y={88} width={34} rows={9} spacing={6} palette={frame}/><rect x="98" y="77" width="40" height="76" rx="3" fill={accent.front} stroke={accent.line}/><Display x={104} y={83} width={28} height={19} palette={palette}/><Handle x={131} y={115} height={17} palette={palette}/><Plate x={104} y={138} width={28} height={10} text="GEN" palette={frame}/><rect x="145" y="78" width="33" height="75" rx="3" fill={panel.front} stroke={panel.line}/><Vent x={151} y={88} width={21} rows={10} spacing={6} palette={frame}/><path d="M84 51V35h13v12" fill={frame.front} stroke={frame.line} strokeWidth="1.2"/><IsoBox x={78} y={49} width={24} height={14} depth={16} palette={frame}/><path d="M46 157h32m71 0h29" stroke={frame.front} strokeWidth="3"/></g>;
}

function WaterTank({palette}) {
  const concrete = materialPalette(palette, 'concrete'), frame = materialPalette(palette, 'frame'), accent = materialPalette(palette, 'accent');
  return <g><GroundShadow/><IsoBox x={58} y={159} width={116} height={18} depth={29} palette={concrete}/><IsoBox x={58} y={51} width={115} height={107} depth={28} palette={palette}/><path d="M96 53v104m38 -104v104M61 85h109M61 121h109" stroke={palette.detail ?? palette.line} strokeWidth="1"/>{[67, 105, 143].map(x => [64, 99, 135].map(y => <rect key={`${x}-${y}`} x={x} y={y} width="22" height="18" rx="3" fill="none" stroke={palette.side}/>))}<path d="M173 68l20 -10m-20 45l20 -10m-20 45l20 -10" stroke={frame.side}/><path d="M186 58v98m12 -104v98m-12 -87l12 -5m-12 20l12 -5m-12 20l12 -5m-12 20l12 -5m-12 20l12 -5m-12 20l12 -5" stroke={frame.front} strokeWidth="2"/><IsoBox x={95} y={39} width={29} height={9} depth={18} palette={frame}/><path d="M60 148H39v20" fill="none" stroke={accent.front} strokeWidth="9"/><ellipse cx="61" cy="148" rx="5" ry="8" fill={accent.top} stroke={accent.line} strokeWidth="1"/><ellipse cx="61" cy="148" rx="2" ry="4" fill={accent.front}/><path d="M35 163h8" stroke={frame.line} strokeWidth="2"/><rect x="72" y="135" width="16" height="6" rx="2" fill={accent.front}/></g>;
}

function Valve({palette}) {
  const frame = materialPalette(palette, 'frame'), accent = materialPalette(palette, 'accent'), concrete = materialPalette(palette, 'concrete'), copper = materialPalette(palette, 'copper');
  return <g><GroundShadow/><IsoBox x={78} y={161} width={75} height={15} depth={22} palette={concrete}/><path d="M31 117h54v29H31m122 -29h49v29h-49" fill={frame.side} stroke={frame.line} strokeWidth="1.2"/><ellipse cx="34" cy="131" rx="9" ry="23" fill={frame.front} stroke={frame.line}/><ellipse cx="202" cy="131" rx="9" ry="23" fill={frame.top} stroke={frame.line}/><ellipse cx="34" cy="131" rx="4" ry="13" fill={frame.side}/><path d="M74 108l37 -12 38 12v47l-38 14 -37 -14Z" fill={palette.front} stroke={palette.line} strokeWidth="1.2"/><path d="M111 110v56m-34 -57l34 12 34 -12" fill="none" stroke={palette.side} strokeWidth="2"/><IsoBox x={98} y={85} width={27} height={23} depth={15} palette={frame}/><IsoBox x={84} y={51} width={54} height={31} depth={20} palette={palette}/><Plate x={91} y={59} width={36} height={12} text="ACT" palette={accent}/><path d="M153 54v32m-9 -16h18" stroke={frame.front} strokeWidth="2.5"/><ellipse cx="153" cy="69" rx="15" ry="10" fill="none" stroke={copper.front} strokeWidth="3" data-iso-material="copper"/>{[45, 193].map(x => <g key={x}><circle cx={x} cy="116" r="2" fill={frame.top}/><circle cx={x} cy="146" r="2" fill={frame.top}/></g>)}</g>;
}

function Camera({palette}) {
  const frame = materialPalette(palette, 'frame'), glass = materialPalette(palette, 'glass'), accent = materialPalette(palette, 'accent');
  return <g><GroundShadow cx={129} rx={72}/><IsoBox x={79} y={142} width={32} height={27} depth={19} palette={frame}/><path d="M93 144v-30h46v-20" fill="none" stroke={frame.front} strokeWidth="9"/><path d="M94 141v-26h46v-20" fill="none" stroke={frame.top} strokeWidth="3"/><path d="M69 53l85 -19 61 28 -85 19Z" fill={palette.top} stroke={palette.line} strokeWidth="1.1"/><path d="M70 53v38l60 28V81Z" fill={palette.front} stroke={palette.line} strokeWidth="1.1"/><path d="M130 81l85 -19v38l-85 19Z" fill={frame.front} stroke={frame.line} strokeWidth="1.1"/><path d="M74 89l50 23v5l-50 -23Z" fill={accent.front}/><ellipse data-iso-material="glass" cx="166" cy="91" rx="15" ry="14" fill={glass.side} stroke={glass.line} strokeWidth="1.2"/><ellipse cx="166" cy="91" rx="9" ry="9" fill={glass.front} stroke={glass.top}/><ellipse cx="164" cy="88" rx="2" ry="2" fill={glass.top}/><path d="M83 76l24 11" stroke={palette.detail ?? palette.line} strokeWidth="1.2"/><circle cx="89" cy="151" r="1.7" fill={frame.side}/><circle cx="102" cy="162" r="1.7" fill={frame.side}/></g>;
}

function FireCabinet({palette}) {
  const accent = materialPalette(palette, 'accent'), frame = materialPalette(palette, 'frame'), glass = materialPalette(palette, 'glass');
  return <g><GroundShadow/><IsoBox x={66} y={59} width={96} height={116} depth={27} palette={palette}/><rect x="73" y="68" width="82" height="98" rx="3" fill={accent.front} stroke={accent.line}/><Plate x={83} y={73} width={61} height={12} text="FIRE" palette={frame}/><rect x="80" y="94" width="66" height="61" rx="3" fill={glass.side} stroke={glass.line}/><circle cx="97" cy="119" r="15" fill={accent.top} stroke={accent.side}/><circle cx="97" cy="119" r="8" fill="none" stroke={accent.side}/><path d="M97 105c-23 0 -23 47 6 38" stroke={accent.top} fill="none" strokeWidth="2"/><rect x="122" y="112" width="13" height="33" rx="5" fill={accent.front} stroke={accent.top}/><path d="M127 109v-5h11m-11 0h-5v8m15 -7v16" stroke={frame.top} strokeWidth="1.5" fill="none"/><Handle x={150} y={113} height={19} palette={palette}/><path d="M72 176v4m83 -4v4" stroke={frame.front} strokeWidth="5"/></g>;
}

function LightingPole({palette}) {
  const frame = materialPalette(palette, 'frame'), concrete = materialPalette(palette, 'concrete'), glass = materialPalette(palette, 'glass');
  return <g><GroundShadow rx={53}/><IsoBox x={95} y={168} width={44} height={10} depth={18} palette={concrete}/><path d="M110 167V53h7v114" fill={palette.front} stroke={palette.line} strokeWidth="1.1"/><path d="M117 53l35 -21h30" fill="none" stroke={frame.front} strokeWidth="5"/><path d="M116 53l36 -21h30" fill="none" stroke={frame.top} strokeWidth="1.5"/><path d="M147 29l38 -10 28 15 -38 10Z" fill={palette.top} stroke={palette.line}/><path d="M147 29v11l28 15V44Z" fill={palette.front} stroke={palette.line}/><path d="M175 44l38 -10v11l-38 10Z" fill={frame.front} stroke={frame.line}/><path d="M153 40l22 11 31 -8v-3l-31 8 -22 -11Z" fill={glass.front} stroke={glass.line} strokeWidth=".6" data-iso-material="glass"/><path d="M181 46l22 -6" stroke={glass.top} strokeWidth=".6"/><path d="M109 94h10m-10 4h10" stroke={palette.side}/><circle cx="109" cy="174" r="1.6" fill={frame.side}/><circle cx="132" cy="174" r="1.6" fill={frame.side}/></g>;
}

function Door({palette}) {
  const frame = materialPalette(palette, 'frame'), glass = materialPalette(palette, 'glass'), accent = materialPalette(palette, 'accent');
  return <g><GroundShadow rx={66}/><IsoBox x={66} y={43} width={107} height={131} depth={22} palette={frame}/><rect x="74" y="50" width="91" height="123" rx="2" fill={frame.side}/><rect x="80" y="54" width="79" height="115" rx="2" fill={palette.front} stroke={palette.line}/><path d="M119 56v111" stroke={palette.detail ?? palette.line}/><rect x="88" y="67" width="22" height="31" rx="2" fill={glass.front} stroke={glass.line}/><rect x="129" y="67" width="22" height="31" rx="2" fill={glass.front} stroke={glass.line}/><path d="M92 92l15 -19m26 19l15 -19" stroke={glass.top} opacity=".45"/><Handle x={110} y={112} height={15} palette={palette}/><Handle x={125} y={112} height={15} palette={palette}/><rect x="87" y="139" width="25" height="19" rx="2" fill={accent.top}/><rect x="128" y="139" width="25" height="19" rx="2" fill={accent.top}/><Vent x={91} y={144} width={17} rows={3} spacing={4} palette={frame}/><Vent x={132} y={144} width={17} rows={3} spacing={4} palette={frame}/><path d="M76 173h87" stroke={frame.top} strokeWidth="2"/></g>;
}

function Building({palette}) {
  const frame = materialPalette(palette, 'frame'), glass = materialPalette(palette, 'glass'), accent = materialPalette(palette, 'accent'), concrete = materialPalette(palette, 'concrete');
  return <g><GroundShadow/><IsoBox x={32} y={79} width={144} height={93} depth={37} palette={palette}/><path d="M27 75l42 -21h154l-42 21Z" fill={frame.top} stroke={frame.line} strokeWidth="1.1"/><path d="M27 75h154v8H27Z" fill={frame.front} stroke={frame.line}/><path d="M181 75l42 -21v8l-42 21Z" fill={frame.side} stroke={frame.line}/><path d="M41 99h29v31H41Z" fill={frame.front} stroke={frame.line}/><path d="M46 104h19v21H46Z" fill={glass.front}/><path d="M55.5 104v21m-9.5 -11h19" stroke={glass.top} strokeWidth="1"/><path d="M87 115h40v31H87Z" fill={frame.front} stroke={frame.line}/><path d="M92 120h30v21H92Z" fill={glass.front}/><path d="M107 120v21m-15 -11h30" stroke={glass.top} strokeWidth="1"/><rect x="140" y="118" width="25" height="54" rx="1" fill={accent.front} stroke={accent.line}/><path d="M160 140v11" stroke={frame.top} strokeWidth="2"/><path d="M184 92l20 -5v26l-20 5Z" fill={glass.front} stroke={glass.line}/><path d="M194 91v22m-7 -10l14 -3" stroke={glass.top} strokeWidth="1"/><path d="M35 164h98" stroke={concrete.side} strokeWidth="4"/><IsoBox x={137} y={174} width={34} height={5} depth={18} palette={concrete}/></g>;
}

function Fence({palette}) {
  const frame = materialPalette(palette, 'frame'), concrete = materialPalette(palette, 'concrete'), accent = materialPalette(palette, 'accent');
  return <g><GroundShadow/><path d="M33 74l171 -36v112L33 187Z" fill={accent.top} opacity=".16"/>{[38, 92, 147, 202].map((x, i) => <g key={x}><IsoBox x={x - 5} y={177 - i * 12} width={12} height={8} depth={8} palette={concrete}/><path d={`M${x - 2.5} ${72 - i * 12}h5v103h-5Z`} fill={palette.front} stroke={frame.line} strokeWidth=".7" data-iso-material="shell"/><path d={`M${x + 1} ${72 - i * 12}v103`} stroke={frame.top} strokeWidth="1.2"/><path d={`M${x - 3} ${78 - i * 12}h6`} stroke={accent.front} strokeWidth="3"/></g>)}<path d="M38 88l164 -36M38 161l164 -36" stroke={frame.front} strokeWidth="3"/>{Array.from({length: 11}, (_, i) => <path key={i} d={`M${47 + 14 * i} ${84 - 3.07 * i}v74`} stroke={palette.side} strokeWidth="2"/>)}<path d="M40 93l53 59 55 -76 53 49M40 156l53 -74 55 59 53 -76" stroke={frame.side} strokeWidth=".8" fill="none" opacity=".5"/></g>;
}

function CableTrench({palette}) {
  const frame = materialPalette(palette, 'frame'), concrete = materialPalette(palette, 'concrete'), copper = materialPalette(palette, 'copper'), accent = materialPalette(palette, 'accent');
  return <g><GroundShadow/><path d="M30 111l132 -73 53 28 -132 74Z" fill={concrete.top} stroke={concrete.line} strokeWidth="1.1"/><path d="M30 111v40l53 30v-41Z" fill={concrete.side} stroke={concrete.line}/><path d="M83 140l132 -74v40L83 181Z" fill={palette.front} stroke={palette.line}/><path d="M41 111l121 -66 41 22 -121 67Z" fill={frame.side}/><path d="M51 113l111 -61m-100 67l111 -61" stroke={copper.front} strokeWidth="3" fill="none"/><path d="M73 125l111 -61" stroke={accent.front} strokeWidth="3" fill="none"/><path d="M114 72l31 -17 52 28 -31 18Z" fill={concrete.top} stroke={concrete.line}/><path d="M84 89l31 -17 52 29 -31 17Z" fill={concrete.front} stroke={concrete.line}/><path d="M54 106l30 -17 52 29 -31 17Z" fill={concrete.top} stroke={concrete.line}/><path d="M120 75l18 -10m-48 27l18 -10m-48 28l18 -10" stroke={frame.side} strokeWidth="1.5"/><path d="M35 148l45 26m10 -2l118 -67" stroke={concrete.top} strokeWidth="1.5"/></g>;
}

function Gantry({palette}) {
  const frame = materialPalette(palette, 'frame'), concrete = materialPalette(palette, 'concrete'), copper = materialPalette(palette, 'copper');
  return <g><GroundShadow/><IsoBox x={37} y={171} width={30} height={10} depth={16} palette={concrete}/><IsoBox x={174} y={139} width={30} height={10} depth={16} palette={concrete}/><path d="M47 173V48m12 121V45m123 100V20m12 121V17" stroke={frame.front} strokeWidth="4"/><path d="M47 53l12 19 -12 19 12 19 -12 19 12 19 -12 19m135 -142l12 19 -12 19 12 19 -12 19 12 19 -12 19" fill="none" stroke={frame.side} strokeWidth="1.7"/><path d="M43 47l154 -34v20L43 67Z" fill={palette.front} stroke={palette.line} strokeWidth="1.1"/><path d="M47 49l19 10 19 -19 19 10 19 -19 19 10 19 -19 19 10" fill="none" stroke={frame.front} strokeWidth="1.3"/><path d="M63 65v14m45 -24v14m45 -24v14" stroke={copper.front} strokeWidth="3"/>{[63, 108, 153].map((x, i) => <g key={x}><ellipse cx={x} cy={81 - i * 10} rx="7" ry="3" fill={palette.insulator} stroke={palette.insulatorDark}/><ellipse cx={x} cy={86 - i * 10} rx="7" ry="3" fill={palette.insulator} stroke={palette.insulatorDark}/><path d={`M${x} ${88 - i * 10}v8`} stroke={frame.front} strokeWidth="2"/></g>)}</g>;
}

function OilPit({palette}) {
  const concrete = materialPalette(palette, 'concrete'), frame = materialPalette(palette, 'frame'), accent = materialPalette(palette, 'accent');
  return <g><GroundShadow/><path d="M29 91l134 -56 53 32 -134 59Z" fill={concrete.top} stroke={concrete.line} strokeWidth="1.1"/><path d="M29 91v55l53 34v-54Z" fill={concrete.side} stroke={concrete.line}/><path d="M82 126l134 -59v56L82 180Z" fill={palette.front} stroke={palette.line}/><path d="M45 93l117 -49 39 23 -117 52Z" fill={frame.side} stroke={frame.line}/><path d="M47 94l37 24 115 -50v25l-115 50 -37 -24Z" fill={concrete.front}/><path d="M66 99l22 14 94 -40 -22 -13Z" fill={concrete.top}/><path d="M31 101l18 11m-18 15l18 11m-3 -18v12m68 6l92 -40m-92 57l92 -40m-60 -18v12m33 -25v12" fill="none" stroke={concrete.line} strokeWidth=".8"/><Plate x={94} y={145} width={39} height={12} text="OIL" palette={frame}/><path d="M153 149h38v14" fill="none" stroke={accent.front} strokeWidth="6"/><path d="M187 161h9" stroke={frame.front} strokeWidth="2"/></g>;
}

const renderers = {
  isoSwitchgear: Switchgear,
  isoRingMainUnit: RingMainUnit,
  isoLowVoltageCabinet: LowVoltageCabinet,
  isoProtectionPanel: ProtectionPanel,
  isoControlPanel: ControlPanel,
  isoDcCharger: DcCharger,
  isoBatteryBank: BatteryBank,
  isoUps: Ups,
  isoCommunicationCabinet: CommunicationCabinet,
  isoCoolingFan: CoolingFan,
  isoWaterPump: WaterPump,
  isoAirConditioner: AirConditioner,
  isoDieselGenerator: DieselGenerator,
  isoWaterTank: WaterTank,
  isoValve: Valve,
  isoCamera: Camera,
  isoFireCabinet: FireCabinet,
  isoLightingPole: LightingPole,
  isoDoor: Door,
  isoBuilding: Building,
  isoFence: Fence,
  isoCableTrench: CableTrench,
  isoGantry: Gantry,
  isoOilPit: OilPit
};

export function StationDevices({kind, palette, contactState}) {
  const Device = Object.hasOwn(renderers, kind) ? renderers[kind] : null;
  return Device ? <g strokeLinejoin="round" strokeLinecap="round" data-device-kind={kind}><Device palette={palette}/></g> : null;
}
