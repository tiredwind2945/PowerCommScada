import React from 'react';
import {Cube} from '@phosphor-icons/react';
import {auxiliaryAsset} from './native-assets.mjs';
import ground from './assets/floors/1F.png';
import upper from './assets/floors/2F.png';
import cables from './assets/floors/cables.png';
import detail from './assets/floors/detail.png';

const floors={'1F':ground,'2F':upper,cables,detail};
const interiors=import.meta.glob('./assets/interiors/*.webp',{eager:true,query:'?url',import:'default'});

export function FloorViewBar({relief,onMode,hasRelief=true,hasSpatial,spatial}){
  return <div className="aux-floor-viewbar" role="group" aria-label="楼层视图">
    <button type="button" aria-pressed={!relief} onClick={()=>onMode(false)}><img className="icon" alt="" src={auxiliaryAsset('grid.svg')}/>平面图</button>
    {hasRelief&&<button type="button" aria-pressed={relief&&!spatial} onClick={()=>onMode(true)}><img className="icon" alt="" src={auxiliaryAsset('layers.svg')}/>2.5D</button>}
    {hasSpatial&&<button type="button" aria-pressed={spatial} onClick={()=>onMode('spatial')}><Cube size={16}/>三维</button>}
  </div>;
}

function AlarmCount({count}){
  if(!count)return null;
  return <b aria-hidden="true">
    <svg viewBox="0 0 16 16" width="0.8em" height="0.8em" fill="none" stroke="currentColor">
      <circle cx="8" cy="8" r="6.5"/><path d="M8 4v5m0 1.5V12" strokeWidth="1.6"/>
    </svg>{count}
  </b>;
}

function roomLabel(room){
  return [room.name,room.equipmentIds.length+' 台设备',room.alarms&&room.alarms+' 台告警',
    room.members.some(({device})=>device.status==='warning')&&'异常',
    room.members.some(({device})=>device.status==='offline')&&'数据未知'].filter(Boolean).join(' · ');
}

export function FloorRelief(props){
  if(props.plan.image)return <IllustratedFloor {...props}/>;
  const {plan,rooms,active,zoom,frame,onRoom,navigation}=props;
  const {zones,bounds:[left,top,right,bottom],walls}=plan;
  const width=right-left,height=bottom-top;
  const byKey=new Map(rooms.map(room=>[room.key,room]));
  return <div className="aux-cutaway" style={{left:(left-frame.x)*zoom,top:(top-frame.y)*zoom,width:width*zoom,height:height*zoom,
    '--depth':Math.max(4,12*zoom)+'px','--distance':Math.max(width,height)*zoom*2.4+'px'}}>
    {walls&&<svg className="aux-cutaway-walls" viewBox={[left,top,width,height].join(' ')} aria-hidden="true">
      <path d={walls} fill="none" stroke="#89939e" strokeWidth="6"/>
      <path d={walls} fill="none" stroke="#f6f8fa" strokeWidth="4" transform="translate(0 -4)"/>
    </svg>}
    {zones.map(zone=>{
      const {key,name,interior,box:[l,t,r,b]}=zone;
      const room=byKey.get(key),chosen=active===key;
      const w=(r-l)*zoom,h=(b-t)*zoom;
      const label=room?roomLabel(room):name;
      const image=interiors['./assets/interiors/'+interior+'.webp'];
      return <div key={key} className="aux-cutaway-room" data-void={zone.void||undefined} data-tone={room?.alarms?'alarm':undefined} data-selected={chosen||undefined}
        style={{left:(l-left)*zoom,top:(t-top)*zoom,width:w,height:h,'--type-size':Math.min(16,Math.max(10,Math.min(w/6,10+4*zoom)))+'px'}}>
        {image&&<img className="aux-interior" src={image} alt="" draggable={false}/>}
        {room?<button type="button" className="aux-room-hit" title={label} aria-label={label} aria-pressed={chosen}
          onPointerDown={navigation.startPan} onPointerMove={navigation.movePan} onPointerUp={navigation.finishPan}
          onPointerCancel={navigation.stopPan} onLostPointerCapture={navigation.stopPan}
          onClick={event=>{if(!navigation.consumePanClick())onRoom(event,room);}}>
          <span className="aux-room-caption"><span>{name}</span><AlarmCount count={room.alarms}/></span>
        </button>:<span className="aux-room-caption">{name}</span>}
      </div>;
    })}
  </div>;
}

function FloorArtwork({image:{file,width,height,warmFinish}}){
  const id=React.useId();
  return <svg viewBox={`0 0 ${width} ${height}`} role="img" aria-label="楼层固定陈设示意">
    <defs>
      <image id={id+'-base'} href={floors[file]} width={width} height={height}/>
      <clipPath id={id+'-warm'}><path d={warmFinish}/></clipPath>
      <filter id={id+'-tile'} x="0" y="0" width="100%" height="100%" colorInterpolationFilters="sRGB">
        {/* Match the prototype's light grey tile. Alpha selects the warm cast
            by red-green difference, tapering off before saturated markings. */}
        <feColorMatrix type="matrix" values="
          .315 .540 .065 0 0
          .184 .663 .061 0 0
          .182 .540 .215 0 0
             7   -7    0 0 0"/>
        <feComponentTransfer result="tile">
          <feFuncA type="table" tableValues="0 .34 .84 1 1 1 1 1 .94 .78 .48 .16 0"/>
        </feComponentTransfer>
        <feMerge><feMergeNode in="SourceGraphic"/><feMergeNode in="tile"/></feMerge>
      </filter>
    </defs>
    <use href={'#'+id+'-base'} filter={`url(#${id}-tile)`}/>
    <use href={'#'+id+'-base'} clipPath={`url(#${id}-warm)`} opacity=".7"/>
  </svg>;
}

function IllustratedFloor({plan,rooms,active,zoom,frame,onRoom,navigation}){
  const id=React.useId();
  const {width,height,regions}=plan.image;
  const byKey=new Map(rooms.map(room=>[room.key,room]));
  return <div className="aux-floor-drawing" style={{width:width*zoom,height:height*zoom,left:-frame.x*zoom,top:-frame.y*zoom}}>
    <FloorArtwork image={plan.image}/>
    {plan.zones.map(({key,name,void:isVoid},index)=>{
      const room=byKey.get(key),chosen=active===key;
      const {l,t,w,h,x,y,points,caption}=regions[index];
      const shape={left:l*zoom,top:t*zoom,width:w*zoom,height:h*zoom,
        clipPath:'polygon('+points.map(([a,b])=>a+'% '+b+'%').join(',')+')'};
      if(isVoid)return <div key={key} className="aux-photo-void" aria-hidden="true" style={shape}/>;
      const label=room?roomLabel(room):name;
      const position={left:x*zoom,top:y*zoom};
      return <div className="aux-photo-zone" key={key} data-tone={room?.alarms?'alarm':undefined} data-active={chosen||undefined}
        data-size={w<150?'compact':w<260?'medium':'wide'}>
        {room&&<button type="button" id={id+'-'+index} className="aux-photo-hit" style={shape} title={label} aria-label={label} aria-pressed={chosen}
          onPointerDown={navigation.startPan} onPointerMove={navigation.movePan} onPointerUp={navigation.finishPan}
          onPointerCancel={navigation.stopPan} onLostPointerCapture={navigation.stopPan}
          onClick={event=>{if(!navigation.consumePanClick())onRoom(event,room);}}>
          <svg viewBox="0 0 100 100" preserveAspectRatio="none" aria-hidden="true">
            <polygon points={points.map(pair=>pair.join(',')).join(' ')} vectorEffect="non-scaling-stroke"/>
          </svg>
        </button>}
        <label htmlFor={room?id+'-'+index:undefined} aria-hidden="true" className="aux-photo-tag" style={position}>{caption||name}
          <AlarmCount count={room?.alarms}/>
        </label>
      </div>;
    })}
  </div>;
}
