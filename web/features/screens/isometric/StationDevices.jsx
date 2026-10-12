import React from 'react';
import {IsoBox, IsoCylinder, GroundShadow, Vent, Plate} from './Primitives.jsx';

// Fixed-view illustrations with original geometry. Panels and lamps represent
// physical parts only; runtime status is supplied separately by the scene renderer.
function Screw({x, y, palette}) {
  return <g stroke={palette.line} strokeWidth="0.8"><circle cx={x} cy={y} r="1.5" fill={palette.side}/><path d={`M${x - 0.8} ${y + 0.8}l1.6 -1.6`}/></g>;
}

function Handle({x, y, palette, height = 16}) {
  return <g stroke={palette.line} strokeWidth="1.2"><rect x={x} y={y} width="4" height={height} rx="1.5" fill={palette.dark}/><path d={`M${x + 1} ${y + 2}v${height - 4}`} stroke={palette.top}/></g>;
}

function Lamps({x, y, count = 3, spacing = 9, palette}) {
  return <g>{Array.from({length: count}, (_, i) => <g key={i}><circle cx={x + i * spacing} cy={y} r="2.4" fill={palette.line}/><circle cx={x + i * spacing} cy={y} r="1.4" fill={palette.top}/></g>)}</g>;
}

function Display({x, y, width = 32, height = 16, palette, text}) {
  return <g><rect x={x} y={y} width={width} height={height} rx="1.5" fill={palette.dark} stroke={palette.line}/><rect x={x + 3} y={y + 3} width={width - 6} height={height - 6} fill={palette.side}/>{text && <text x={x + width / 2} y={y + height / 2 + 2.4} textAnchor="middle" fill={palette.top} fontSize="6" fontFamily="sans-serif">{text}</text>}</g>;
}

function Cabinet({palette, children, label, width = 80, x = 72, y = 42, height = 130, depth = 25}) {
  return <g><GroundShadow/><IsoBox x={x - 5} y={y + height} width={width + 10} height={9} depth={depth} palette={palette} front={palette.side}/><IsoBox x={x} y={y} width={width} height={height} depth={depth} palette={palette}/><path d={`M${x + 6} ${y + 6}H${x + width - 6}V${y + height - 6}H${x + 6}Z`} fill="none" stroke={palette.line} strokeWidth="1"/>{label && <Plate x={x + 9} y={y + 10} width={width - 18} height={12} text={label} palette={palette}/>}<Screw x={x + 5} y={y + 5} palette={palette}/><Screw x={x + width - 5} y={y + 5} palette={palette}/><Screw x={x + 5} y={y + height - 5} palette={palette}/><Screw x={x + width - 5} y={y + height - 5} palette={palette}/>{children}</g>;
}

function Switchgear({palette}) {
  return <Cabinet palette={palette} label="HV"><Display x={85} y={73} width={34} height={17} palette={palette}/><Lamps x={89} y={98} palette={palette}/><path d="M79 108h65M79 148h65" stroke={palette.line}/><rect x="88" y="119" width="39" height="21" rx="2" fill={palette.side} stroke={palette.line}/><path d="M93 129h29M94 125v8m27 -8v8" stroke={palette.dark} strokeWidth="2"/><circle cx="108" cy="154" r="3" fill={palette.dark}/><Handle x={136} y={80} height={19} palette={palette}/><Handle x={136} y={122} height={14} palette={palette}/><Vent x={82} y={159} width={53} rows={2} spacing={4} palette={palette}/></Cabinet>;
}

function RingMainUnit({palette}) {
  return <g><GroundShadow/><IsoBox x={30} y={166} width={161} height={12} depth={24} palette={palette} front={palette.side}/><IsoBox x={35} y={69} width={151} height={97} depth={24} palette={palette}/><path d="M85 73v88m50 -88v88" stroke={palette.line}/>{[40, 90, 140].map((x, i) => <g key={x}><Plate x={x} y={78} width={40} height={10} text={['IN', 'OUT', 'CB'][i]} palette={palette}/><path d={`M${x + 20} 97v9m0 13v12m-9 0h18`} stroke={palette.dark} strokeWidth="1.5"/><path d={`M${x + 20} 118l7 -11`} stroke={palette.line} strokeWidth="2.5"/><circle cx={x + 20} cy="108" r="2" fill={palette.top} stroke={palette.line}/><rect x={x + 4} y="141" width="31" height="13" rx="1" fill={palette.side} stroke={palette.line}/><Handle x={x + 38} y={107} height={13} palette={palette}/></g>)}<path d="M43 62h135" stroke={palette.top} strokeWidth="2"/></g>;
}

function LowVoltageCabinet({palette}) {
  return <Cabinet palette={palette} label="LV"><Display x={84} y={71} width={45} height={16} palette={palette}/><Handle x={137} y={72} palette={palette}/><path d="M79 95h65" stroke={palette.line}/>{[102, 121, 140].map(y => <g key={y}><rect x="83" y={y} width="48" height="14" rx="1" fill={palette.side} stroke={palette.line}/><path d={`M88 ${y + 4}h16m-16 4h16`} stroke={palette.dark}/><rect x="112" y={y + 3} width="10" height="8" rx="1" fill={palette.dark}/><circle cx="139" cy={y + 7} r="2" fill={palette.top} stroke={palette.line}/></g>)}<Vent x={84} y={161} width={50} rows={2} spacing={3} palette={palette}/></Cabinet>;
}

function ProtectionPanel({palette}) {
  return <Cabinet palette={palette} label="RELAY">{[76, 112].map(y => <g key={y}><rect x="83" y={y} width="51" height="28" rx="1" fill={palette.dark} stroke={palette.line}/><Display x={87} y={y + 4} width={26} height={12} palette={palette}/><Lamps x={117} y={y + 8} count={2} spacing={8} palette={palette}/><path d={`M88 ${y + 21}h8m5 0h8m5 0h8`} stroke={palette.side} strokeWidth="2"/></g>)}<Handle x={139} y={107} height={20} palette={palette}/><rect x="87" y="150" width="41" height="8" fill={palette.side} stroke={palette.line}/><path d="M91 154h6m5 0h6m5 0h6" stroke={palette.line}/></Cabinet>;
}

function ControlPanel({palette}) {
  return <Cabinet palette={palette} label="CONTROL"><Display x={85} y={74} width={45} height={25} palette={palette}/><path d="M90 111h36m-18 0v10m-6 0h12m-6 8v13m-18 0h36m-28 0v9m21 -9v9" fill="none" stroke={palette.dark} strokeWidth="1.4"/><rect x="104" y="122" width="8" height="7" fill={palette.side} stroke={palette.line}/><circle cx="98" cy="154" r="3" fill={palette.top} stroke={palette.line}/><circle cx="119" cy="154" r="3" fill={palette.top} stroke={palette.line}/><Handle x={139} y={106} height={20} palette={palette}/></Cabinet>;
}

function DcCharger({palette}) {
  return <Cabinet palette={palette} label="DC"><Display x={85} y={74} width={46} height={19} palette={palette}/><Lamps x={88} y={103} count={4} palette={palette}/>{[114, 138].map(y => <g key={y}>{[85, 109].map(x => <g key={x}><rect x={x} y={y} width="20" height="20" rx="1.5" fill={palette.side} stroke={palette.line}/><path d={`M${x + 4} ${y + 6}h12m-12 4h12m-12 4h12`} stroke={palette.dark} strokeWidth="1"/><circle cx={x + 16} cy={y + 3} r="1.2" fill={palette.top}/></g>)}</g>)}<Handle x={139} y={111} height={22} palette={palette}/><path d="M90 165h40" stroke={palette.line}/></Cabinet>;
}

function BatteryBank({palette}) {
  return <g><GroundShadow/><path d="M41 62v108m118 -122v126m51 -113v99" stroke={palette.dark} strokeWidth="5"/><path d="M39 86h122l49 -22M39 130h122l49 -22M39 172h122l49 -22" fill="none" stroke={palette.line} strokeWidth="5"/>{[78, 121].map(y => <g key={y}>{[46, 74, 102, 130].map(x => <g key={x}><IsoBox x={x} y={y} width={22} height={29} depth={13} palette={palette} front={palette.side}/><path d={`M${x + 5} ${y - 2}v-4m11 -1v5`} stroke={palette.dark} strokeWidth="3"/><path d={`M${x + 5} ${y + 5}h4m-2 -2v4m9 -2h4`} stroke={palette.top} strokeWidth="1"/><rect x={x + 5} y={y + 16} width="13" height="7" fill={palette.front}/></g>)}</g>)}<path d="M51 70h22m6 -2h22m6 -2h22m6 -2h19M51 113h22m6 -2h22m6 -2h22m6 -2h19" stroke={palette.accent} strokeWidth="2" fill="none"/><Plate x={176} y={121} width={25} height={13} text="DC" palette={palette}/></g>;
}

function Ups({palette}) {
  return <Cabinet palette={palette} label="UPS" width={86} x={68}><rect x="80" y="72" width="61" height="29" rx="2" fill={palette.dark} stroke={palette.line}/><Display x={86} y={77} width={30} height={15} palette={palette}/><Lamps x={126} y={81} count={2} spacing={8} palette={palette}/><path d="M124 92h12" stroke={palette.side} strokeWidth="2"/><Vent x={82} y={113} width={56} rows={8} spacing={5} palette={palette}/><Handle x={145} y={113} height={20} palette={palette}/><path d="M80 162h62" stroke={palette.line}/></Cabinet>;
}

function CommunicationCabinet({palette}) {
  return <Cabinet palette={palette} label="NET"><rect x="83" y="72" width="49" height="86" rx="2" fill={palette.dark} stroke={palette.line}/><path d="M88 77v74m38 -74v74" stroke={palette.side} strokeWidth="1.5"/>{[80, 96, 112, 133].map((y, i) => <g key={y}><rect x="90" y={y} width="34" height={i === 3 ? 17 : 10} rx="1" fill={palette.front} stroke={palette.line}/>{[94, 101, 108, 115].map(x => <rect key={x} x={x} y={y + 3} width="4" height="3" fill={palette.dark}/>)}{i < 3 && <path d={`M120 ${y + 4}v3`} stroke={palette.side} strokeWidth="1.5"/>}</g>)}<path d="M124 92c10 0 10 24 0 24m0 -8c8 0 8 23 0 23" stroke={palette.accent} strokeWidth="1.7" fill="none"/><Handle x={139} y={112} height={19} palette={palette}/></Cabinet>;
}

function CoolingFan({palette}) {
  return <g><GroundShadow/><IsoBox x={66} y={165} width={101} height={13} depth={25} palette={palette} front={palette.side}/><path d="M79 142v22m64 -22v22" stroke={palette.dark} strokeWidth="8"/><IsoCylinder cx={113} cy={73} width={116} height={74} palette={palette}/><ellipse cx="113" cy="115" rx="56" ry="49" fill={palette.dark} stroke={palette.line} strokeWidth="2"/><ellipse cx="113" cy="115" rx="46" ry="41" fill={palette.side}/><path d="M111 112c-31 -34 -47 -17 -28 -1 8 7 14 11 28 1Zm6 1c40 -12 43 14 20 18 -10 2 -17 0 -20 -18Zm-3 8c-3 44 -28 37 -23 15 2 -10 8 -15 23 -15Z" fill={palette.front} stroke={palette.line}/><circle cx="113" cy="116" r="10" fill={palette.top} stroke={palette.line}/><ellipse cx="113" cy="115" rx="49" ry="44" fill="none" stroke={palette.line}/><ellipse cx="113" cy="115" rx="32" ry="29" fill="none" stroke={palette.line}/><path d="M64 115h98m-49 -43v86m-34 -74l69 63m-69 0l69 -63" stroke={palette.line} strokeWidth="1" opacity="0.65"/></g>;
}

function WaterPump({palette}) {
  return <g><GroundShadow/><IsoBox x={34} y={165} width={166} height={13} depth={25} palette={palette} front={palette.side}/><IsoBox x={62} y={150} width={57} height={13} depth={18} palette={palette} front={palette.dark}/><IsoCylinder cx={89} cy={116} width={71} height={31} palette={palette}/><ellipse cx="55" cy="132" rx="10" ry="16" fill={palette.top} stroke={palette.line}/><path d="M58 125h62m-62 6h62m-62 6h62" stroke={palette.side} strokeWidth="2"/><IsoBox x={75} y={94} width={26} height={15} depth={12} palette={palette}/><path d="M124 136c0 -25 37 -33 54 -15 19 21 1 46 -24 43 -20 -2 -28 -13 -30 -28Z" fill={palette.front} stroke={palette.line} strokeWidth="2"/><circle cx="155" cy="139" r="17" fill={palette.side} stroke={palette.line}/><circle cx="155" cy="139" r="7" fill={palette.dark} stroke={palette.line}/><path d="M163 111V75h22v44" fill={palette.front} stroke={palette.line} strokeWidth="2"/><ellipse cx="174" cy="76" rx="15" ry="6" fill={palette.top} stroke={palette.line}/><ellipse cx="174" cy="76" rx="8" ry="3" fill={palette.dark}/><path d="M179 140h28v18h-38" fill={palette.side} stroke={palette.line}/><ellipse cx="205" cy="149" rx="5" ry="12" fill={palette.top} stroke={palette.line}/><path d="M67 157v6m42 -11v10m34 -1v6m28 -5v5" stroke={palette.dark} strokeWidth="4"/></g>;
}

function AirConditioner({palette}) {
  return <g><GroundShadow/><IsoBox x={53} y={69} width={115} height={103} depth={30} palette={palette}/><Plate x={64} y={78} width={48} height={11} text="AC" palette={palette}/><circle cx="102" cy="133" r="30" fill={palette.dark} stroke={palette.line}/><circle cx="102" cy="133" r="23" fill={palette.side}/><path d="M99 130c-17 -27 -34 -12 -14 -1l14 1Zm7 0c30 -2 27 20 8 11l-8 -11Zm-4 7c-8 30 -26 16 -10 4l10 -4Z" fill={palette.front} stroke={palette.line}/><circle cx="102" cy="133" r="5" fill={palette.top}/><circle cx="102" cy="133" r="25" fill="none" stroke={palette.line}/><path d="M72 133h60m-30 -30v60m-22 -52l44 44m-44 0l44 -44" stroke={palette.line}/><Vent x={143} y={106} width={16} rows={9} spacing={5} palette={palette}/><path d="M58 173v6m104 -6v6" stroke={palette.dark} strokeWidth="6"/><path d="M191 99v54l-9 4m9 -7l9 -4" fill="none" stroke={palette.side} strokeWidth="3"/></g>;
}

function DieselGenerator({palette}) {
  return <g><GroundShadow/><IsoBox x={28} y={163} width={169} height={15} depth={29} palette={palette} front={palette.dark}/><IsoBox x={38} y={66} width={146} height={96} depth={30} palette={palette}/><path d="M96 71v84m44 -84v84" stroke={palette.line}/><Vent x={46} y={90} width={41} rows={11} spacing={5} palette={palette}/><Vent x={148} y={85} width={27} rows={12} spacing={5} palette={palette}/><Display x={103} y={82} width={28} height={19} palette={palette}/><Handle x={130} y={112} height={17} palette={palette}/><Plate x={103} y={138} width={27} height={11} text="GEN" palette={palette}/><path d="M84 51V35h13v12" fill={palette.side} stroke={palette.line} strokeWidth="2"/><IsoBox x={78} y={49} width={24} height={14} depth={16} palette={palette} front={palette.dark}/><path d="M74 53h8" stroke={palette.top} strokeWidth="1.5"/><path d="M46 157h32m71 0h29" stroke={palette.dark} strokeWidth="3"/></g>;
}

function WaterTank({palette}) {
  return <g><GroundShadow/><IsoBox x={58} y={159} width={116} height={18} depth={29} palette={palette} front={palette.side}/><IsoBox x={58} y={51} width={115} height={107} depth={28} palette={palette}/><path d="M96 53v104m38 -104v104M61 85h109M61 121h109" stroke={palette.line} strokeWidth="1.2"/>{[67, 105, 143].map(x => [64, 99, 135].map(y => <rect key={`${x}-${y}`} x={x} y={y} width="22" height="18" rx="2" fill="none" stroke={palette.side}/>))}<path d="M173 68l20 -10m-20 45l20 -10m-20 45l20 -10" stroke={palette.line}/><path d="M186 58v98m12 -104v98m-12 -87l12 -5m-12 20l12 -5m-12 20l12 -5m-12 20l12 -5m-12 20l12 -5m-12 20l12 -5" stroke={palette.dark} strokeWidth="2"/><IsoBox x={95} y={39} width={29} height={9} depth={18} palette={palette}/><path d="M60 148H39v20" fill="none" stroke={palette.side} strokeWidth="7"/><path d="M35 163h8" stroke={palette.line} strokeWidth="2"/></g>;
}

function Valve({palette}) {
  return <g><GroundShadow/><IsoBox x={78} y={161} width={75} height={15} depth={22} palette={palette} front={palette.side}/><path d="M31 117h54v29H31m122 -29h49v29h-49" fill={palette.side} stroke={palette.line} strokeWidth="2"/><ellipse cx="34" cy="131" rx="9" ry="23" fill={palette.front} stroke={palette.line}/><ellipse cx="202" cy="131" rx="9" ry="23" fill={palette.top} stroke={palette.line}/><ellipse cx="34" cy="131" rx="4" ry="13" fill={palette.dark}/><path d="M74 108l37 -12 38 12v47l-38 14 -37 -14Z" fill={palette.front} stroke={palette.line} strokeWidth="2"/><path d="M111 110v56m-34 -57l34 12 34 -12" fill="none" stroke={palette.side} strokeWidth="2"/><IsoBox x={98} y={85} width={27} height={23} depth={15} palette={palette} front={palette.dark}/><IsoBox x={84} y={51} width={54} height={31} depth={20} palette={palette}/><Plate x={91} y={59} width={36} height={12} text="ACT" palette={palette}/><path d="M153 54v32m-9 -16h18" stroke={palette.line} strokeWidth="3"/><ellipse cx="153" cy="69" rx="15" ry="10" fill="none" stroke={palette.dark} strokeWidth="3"/>{[45, 193].map(x => <g key={x}><circle cx={x} cy="116" r="2" fill={palette.dark}/><circle cx={x} cy="146" r="2" fill={palette.dark}/></g>)}</g>;
}

function Camera({palette}) {
  return <g><GroundShadow cx={129} rx={72}/><IsoBox x={79} y={142} width={32} height={27} depth={19} palette={palette} front={palette.side}/><path d="M93 144v-30h46v-20" fill="none" stroke={palette.dark} strokeWidth="9"/><path d="M94 141v-26h46v-20" fill="none" stroke={palette.side} strokeWidth="4"/><path d="M69 53l85 -19 61 28 -85 19Z" fill={palette.top} stroke={palette.line} strokeWidth="1.5"/><path d="M70 53v38l60 28V81Z" fill={palette.front} stroke={palette.line} strokeWidth="1.5"/><path d="M130 81l85 -19v38l-85 19Z" fill={palette.side} stroke={palette.line} strokeWidth="1.5"/><path d="M76 56l62 -14 47 21 -62 14Z" fill={palette.top}/><ellipse cx="166" cy="91" rx="15" ry="14" fill={palette.dark} stroke={palette.line} strokeWidth="2"/><ellipse cx="166" cy="91" rx="8" ry="8" fill={palette.side} stroke={palette.top}/><ellipse cx="164" cy="88" rx="2" ry="2" fill={palette.top}/><path d="M84 76l23 10" stroke={palette.line} strokeWidth="2"/><Screw x={88} y={151} palette={palette}/><Screw x={101} y={162} palette={palette}/></g>;
}

function FireCabinet({palette}) {
  const fire = palette;
  return <g><GroundShadow/><IsoBox x={66} y={59} width={96} height={116} depth={27} palette={fire}/><path d="M73 68h82v98H73Z" fill="none" stroke={fire.line}/><Plate x={83} y={72} width={61} height={12} text="FIRE" palette={fire}/><rect x="80" y="95" width="66" height="60" rx="2" fill={fire.dark} stroke={fire.line}/><circle cx="97" cy="119" r="15" fill={fire.side} stroke={fire.top}/><circle cx="97" cy="119" r="8" fill="none" stroke={fire.top}/><path d="M97 105c-23 0 -23 47 6 38" stroke={fire.top} fill="none" strokeWidth="2"/><rect x="122" y="112" width="13" height="33" rx="5" fill={fire.front} stroke={fire.top}/><path d="M127 109v-5h11m-11 0h-5v8m15 -7v16" stroke={fire.top} strokeWidth="2" fill="none"/><Handle x={150} y={113} height={19} palette={fire}/><path d="M72 176v4m83 -4v4" stroke={fire.dark} strokeWidth="5"/></g>;
}

function LightingPole({palette}) {
  return <g><GroundShadow rx={53}/><IsoBox x={95} y={168} width={44} height={10} depth={18} palette={palette} front={palette.side}/><path d="M110 167V53h7v114" fill={palette.front} stroke={palette.line} strokeWidth="1.5"/><path d="M117 53l35 -21h30" fill="none" stroke={palette.dark} strokeWidth="5"/><path d="M116 53l36 -21h30" fill="none" stroke={palette.top} strokeWidth="2"/><path d="M147 29l38 -10 28 15 -38 10Z" fill={palette.top} stroke={palette.line}/><path d="M147 29v11l28 15V44Z" fill={palette.front} stroke={palette.line}/><path d="M175 44l38 -10v11l-38 10Z" fill={palette.side} stroke={palette.line}/><path d="M181 46l26 -7" stroke={palette.insulator} strokeWidth="3"/><path d="M109 94h10m-10 4h10" stroke={palette.side}/><Screw x={109} y={174} palette={palette}/><Screw x={132} y={174} palette={palette}/></g>;
}

function Door({palette}) {
  return <g><GroundShadow rx={66}/><IsoBox x={66} y={43} width={107} height={131} depth={22} palette={palette} front={palette.side}/><rect x="74" y="50" width="91" height="123" fill={palette.dark} stroke={palette.line}/><rect x="80" y="54" width="79" height="115" fill={palette.front} stroke={palette.line}/><path d="M119 56v111" stroke={palette.line}/><rect x="88" y="67" width="22" height="31" fill={palette.side} stroke={palette.line}/><rect x="129" y="67" width="22" height="31" fill={palette.side} stroke={palette.line}/><path d="M91 93l16 -20m25 20l16 -20" stroke={palette.top} opacity="0.55"/><Handle x={110} y={112} height={15} palette={palette}/><Handle x={125} y={112} height={15} palette={palette}/><Vent x={88} y={143} width={23} rows={3} spacing={4} palette={palette}/><Vent x={129} y={143} width={23} rows={3} spacing={4} palette={palette}/><path d="M76 173h87" stroke={palette.top} strokeWidth="2"/></g>;
}

function Building({palette}) {
  return <g><GroundShadow/><IsoBox x={32} y={79} width={144} height={93} depth={37} palette={palette} front={palette.front}/><path d="M27 75l42 -21h154l-42 21Z" fill={palette.top} stroke={palette.line} strokeWidth="1.5"/><path d="M27 75h154v8H27Z" fill={palette.front} stroke={palette.line}/><path d="M181 75l42 -21v8l-42 21Z" fill={palette.side} stroke={palette.line}/><path d="M41 99h29v31H41Z" fill={palette.dark} stroke={palette.line}/><path d="M47 104h18v21H47Z" fill={palette.side}/><path d="M56 104v21m-9 -11h18" stroke={palette.top}/><path d="M87 115h40v31H87Z" fill={palette.dark} stroke={palette.line}/><path d="M93 120h28v21H93Z" fill={palette.side}/><path d="M107 120v21m-14 -11h28" stroke={palette.top}/><rect x="140" y="118" width="25" height="54" fill={palette.side} stroke={palette.line}/><path d="M161 140v11" stroke={palette.dark} strokeWidth="2"/><path d="M184 92l20 -5v26l-20 5Z" fill={palette.dark} stroke={palette.line}/><path d="M194 91v22m-7 -10l14 -3" stroke={palette.side}/><path d="M35 164h98" stroke={palette.side} strokeWidth="3"/><IsoBox x={137} y={174} width={34} height={5} depth={18} palette={palette} front={palette.side}/></g>;
}

function Fence({palette}) {
  return <g><GroundShadow/><path d="M33 74l171 -36v112L33 187Z" fill={palette.top} opacity="0.12"/>{[38, 92, 147, 202].map((x, i) => <g key={x}><IsoBox x={x - 5} y={177 - i * 12} width={12} height={8} depth={8} palette={palette} front={palette.side}/><path d={`M${x} ${72 - i * 12}v${103}`} stroke={palette.dark} strokeWidth="5"/><path d={`M${x + 1} ${72 - i * 12}v${103}`} stroke={palette.top} strokeWidth="1.5"/></g>)}<path d="M38 88l164 -36M38 161l164 -36" stroke={palette.line} strokeWidth="3"/>{Array.from({length: 11}, (_, i) => <path key={i} d={`M${47 + 14 * i} ${84 - 3.07 * i}v74`} stroke={palette.side} strokeWidth="2"/>)}<path d="M40 93l53 59 55 -76 53 49M40 156l53 -74 55 59 53 -76" stroke={palette.line} strokeWidth="1" fill="none" opacity="0.6"/></g>;
}

function CableTrench({palette}) {
  return <g><GroundShadow/><path d="M30 111l132 -73 53 28 -132 74Z" fill={palette.dark} stroke={palette.line} strokeWidth="1.5"/><path d="M30 111v40l53 30v-41Z" fill={palette.side} stroke={palette.line}/><path d="M83 140l132 -74v40L83 181Z" fill={palette.front} stroke={palette.line}/><path d="M41 111l121 -66 41 22 -121 67Z" fill={palette.dark}/><path d="M51 113l111 -61m-100 67l111 -61m-100 67l111 -61" stroke={palette.accent} strokeWidth="3" fill="none"/><path d="M114 72l31 -17 52 28 -31 18Z" fill={palette.top} stroke={palette.line}/><path d="M84 89l31 -17 52 29 -31 17Z" fill={palette.front} stroke={palette.line}/><path d="M54 106l30 -17 52 29 -31 17Z" fill={palette.top} stroke={palette.line}/><path d="M120 75l18 -10m-48 27l18 -10m-48 28l18 -10" stroke={palette.side} strokeWidth="2"/><path d="M35 148l45 26m10 -2l118 -67" stroke={palette.top} strokeWidth="2"/></g>;
}

function Gantry({palette}) {
  return <g><GroundShadow/><IsoBox x={37} y={171} width={30} height={10} depth={16} palette={palette} front={palette.side}/><IsoBox x={174} y={139} width={30} height={10} depth={16} palette={palette} front={palette.side}/><path d="M47 173V48m12 121V45m123 100V20m12 121V17" stroke={palette.line} strokeWidth="4"/><path d="M47 53l12 19 -12 19 12 19 -12 19 12 19 -12 19m135 -142l12 19 -12 19 12 19 -12 19 12 19 -12 19" fill="none" stroke={palette.side} strokeWidth="2"/><path d="M43 47l154 -34v20L43 67Z" fill={palette.front} stroke={palette.line} strokeWidth="2"/><path d="M47 49l19 10 19 -19 19 10 19 -19 19 10 19 -19 19 10" fill="none" stroke={palette.line} strokeWidth="1.5"/><path d="M63 65v14m45 -24v14m45 -24v14" stroke={palette.dark} strokeWidth="3"/>{[63, 108, 153].map((x, i) => <g key={x}><ellipse cx={x} cy={81 - i * 10} rx="7" ry="3" fill={palette.insulator} stroke={palette.insulatorDark}/><ellipse cx={x} cy={86 - i * 10} rx="7" ry="3" fill={palette.insulator} stroke={palette.insulatorDark}/><path d={`M${x} ${88 - i * 10}v8`} stroke={palette.line} strokeWidth="2"/></g>)}</g>;
}

function OilPit({palette}) {
  return <g><GroundShadow/><path d="M29 91l134 -56 53 32 -134 59Z" fill={palette.top} stroke={palette.line} strokeWidth="1.5"/><path d="M29 91v55l53 34v-54Z" fill={palette.side} stroke={palette.line}/><path d="M82 126l134 -59v56L82 180Z" fill={palette.front} stroke={palette.line}/><path d="M45 93l117 -49 39 23 -117 52Z" fill={palette.dark} stroke={palette.line}/><path d="M47 94l37 24 115 -50v25l-115 50 -37 -24Z" fill={palette.side}/><path d="M66 99l22 14 94 -40 -22 -13Z" fill={palette.top} opacity="0.55"/><path d="M31 101l18 11m-18 15l18 11m-3 -18v12m68 6l92 -40m-92 57l92 -40m-60 -18v12m33 -25v12" fill="none" stroke={palette.line} strokeWidth="1"/><Plate x={94} y={145} width={39} height={12} text="OIL" palette={palette}/><path d="M153 149h38v14" fill="none" stroke={palette.side} strokeWidth="6"/><path d="M187 161h9" stroke={palette.line} strokeWidth="2"/></g>;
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
