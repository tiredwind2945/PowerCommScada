import React,{useImperativeHandle,useLayoutEffect,useMemo,useRef,useState} from 'react';
import {CaretRight,Drop,Fan,Flask,Question,Thermometer,Warning} from '@phosphor-icons/react';
import {EquipmentMapIcon} from '../EquipmentMapIcon.jsx';
import {layoutFloor} from './floor-labels.mjs';

const symbols={sensor:Thermometer,water:Drop,fan:Fan,sf6:Flask};
const names={sensor:'温湿度',water:'水浸',fan:'风机',sf6:'SF₆',air:'空调',light:'照明',smoke:'烟感',pump:'水泵'};
export const typeName=view=>names[view.visualId]||view.typeLabel||'设备';
const title=item=>[item.device.name,item.status,item.reading,item.provisional&&'位置待复核'].filter(Boolean).join(' · ');
const position=({x,y,w,h})=>({left:x,top:y,width:w,height:h});
export function SymbolIcon({view}){
  const Icon=symbols[view.visualId];
  return Icon?<Icon size={18} weight="bold" aria-hidden="true"/>:<EquipmentMapIcon compact view={view}/>;
}
export function Issue({item}){
  const Icon=item.tone==='offline'?Question:Warning;
  return item.priority<3?<Icon size={15} weight="bold" aria-hidden="true"/>:null;
}
export function FloorRoomSummary({name,n,types,first,issues}){
  return <>
    <span className="floor3d-heading"><strong>{name}</strong>{n} 台<CaretRight size={13}/></span>
    <span className="floor3d-types">{types.slice(0,3).map(({view,key,count})=><span key={key}>
      <SymbolIcon view={view}/><span>{typeName(view)}</span>{count}</span>)}{types.length>3&&'+'+(types.length-3)}</span>
    {issues>0&&<span className="floor3d-issue"><Issue item={first}/><strong>{first.code} {first.tone==='alarm'?first.cause:first.status}</strong>
      <b>{first.reading||(first.tone==='alarm'&&first.quality)}{issues>1&&' +'+(issues-1)}</b></span>}
  </>;
}
function RoomLabel({box,showNames,focused,choose}){
  const {room,types,compact,n,first,issues,provisional}=box;
  const summary=types?.map(({view,count})=>typeName(view)+' '+count+' 台').join('，');
  const caption=[room.name,(n??room.equipmentIds.length)+' 台设备',summary,
    issues?title(first):room.alarms&&room.alarms+' 台告警',issues>1&&'另有 '+(issues-1)+' 台异常',provisional&&'位置待复核'].filter(Boolean).join('，');
  return <button type="button" style={position(box)} title={caption} aria-label={caption} aria-pressed={room.key===focused}
    className={types?'floor3d-card':'floor3d-room'} data-tone={first?.tone||(room.alarms?'alarm':'normal')}
    data-provisional={provisional||undefined} data-compact={compact||undefined}
    onClick={()=>choose({type:'room',key:room.key,id:issues?first.equipmentId:undefined})}>
    {!types?<>{room.name}{room.alarms>0&&<b>⚠ {room.alarms}</b>}</>:compact?<><span><SymbolIcon view={first.view}/>{n}</span>
      {showNames&&<strong>{room.name}</strong>}</>:
      <FloorRoomSummary name={showNames?room.name:'设备'} {...{n,types,first,issues}}/>}
  </button>;
}

function DevicePin({box,chosenId,choose,inspect,toggle}){
  const {point,x,y,first,count,detail,key}=box;
  const active=chosenId&&count>1?box.items.find(item=>item.equipmentId===chosenId):first;
  const dx=x-point.x,dy=y-point.y,length=Math.hypot(dx,dy);
  return <>
    {length>8&&<i aria-hidden="true" className="floor3d-leader" style={{left:point.x,top:point.y,width:length,transform:'rotate('+Math.atan2(dy,dx)+'rad)'}}/>}
    <button type="button" className="floor3d-pin" data-tone={first.tone} data-provisional={first.provisional||undefined}
      style={position(box)} aria-pressed={!!chosenId} data-equipment-id={active.equipmentId}
      aria-label={count>1?count+' 台设备，展开选择，'+title(active):title(first)}
      onMouseEnter={()=>inspect(key)} onMouseLeave={()=>inspect('')} onFocus={()=>inspect(key)} onBlur={()=>inspect('')}
      onClick={event=>count>1?toggle(key,event.currentTarget):choose({type:'device',key:first.equipmentId,room:first.roomKey})}>
      <SymbolIcon view={active.view}/>{detail&&<strong>{active.code}</strong>}<Issue item={first}/>
      {box.alert&&<><strong>{first.cause}</strong><b>{first.quality||first.reading}</b></>}
      {count>1&&<b className="floor3d-count">{count}</b>}
    </button>
  </>;
}

function DeviceDetail({box,selected,frame,open,choose,close}){
  const panel=useRef(null);
  useLayoutEffect(()=>{if(open)panel.current?.querySelector('button')?.focus({preventScroll:true});},[open,box.key]);
  const {items,x,y}=box;
  const first=items.find(item=>item.equipmentId===selected)||box.first;
  // Leave the physical device below its tag visible while reading its value.
  const above=!open&&box.first.model?y>135:y>frame.height/2,w=Math.min(245,frame.width-12);
  const style={width:w,left:Math.max(6,Math.min(frame.width-w-6,x-w/2)),
    [above?'bottom':'top']:(above?frame.height-y:y)+25,maxHeight:Math.max(80,(above?y:frame.height-y)-30)};
  if(open)return <div className="floor3d-picker" ref={panel} role="group" aria-label="选择重叠设备" style={style}
    onBlur={event=>{if(!event.currentTarget.contains(event.relatedTarget))close(false);}}
    onKeyDown={event=>{if(event.key==='Escape'){event.stopPropagation();close(true);}}}>
    {[...new Map(items.map(item=>[item.equipmentId,item])).values()].sort((a,b)=>a.priority-b.priority).map(item=>
      <button type="button" key={item.equipmentId} data-tone={item.tone} onClick={()=>{
        close(true);choose({type:'device',key:item.equipmentId,room:item.roomKey});
      }}><SymbolIcon view={item.view}/><span>{item.device.name}<small>{item.status}</small></span><Issue item={item}/></button>)}
  </div>;
  return <div data-device-label="" data-tone={first.tone} style={style}>
    <strong>{first.device.name}</strong><span><Issue item={first}/>{first.status} {first.reading}</span>
    <small>{first.provisional?'位置待复核 · ':''}{typeName(first.view)} · {first.clock}</small>
  </div>;
}

// Only the overlay follows camera frames. Live values and the rest of the
// location directory do not re-render during orbit or zoom.
export function FloorLabels({ref,rooms,symbols,selected,focused,expanded,showNames,onlyIssues,levels,screenId,choose}){
  const [frame,project]=useState(null),[hover,inspect]=useState(''),[picker,setPicker]=useState(null);
  const previous=useRef(new Set());
  useImperativeHandle(ref,()=>project,[]);
  const layout=useMemo(()=>frame&&!levels?layoutFloor(frame,rooms,symbols,expanded,showNames,onlyIssues,previous.current):null,
    [frame,rooms,symbols,expanded,showNames,onlyIssues,levels]);
  useLayoutEffect(()=>{previous.current=layout?.dense||new Set();},[layout]);
  const open=layout?.placed.find(box=>box.key===picker?.key&&box.count>1);
  useLayoutEffect(()=>{if(picker&&!open)setPicker(null);},[picker,open]);
  if(!frame)return null;
  if(levels)return <div className="floor3d-labels">{levels.map(layer=>{
    const point=frame.points.get('floor:'+layer.screenId);
    return point&&<button type="button" className="floor3d-level" key={layer.screenId} style={position({...point,x:Math.max(45,point.x)})}
      aria-pressed={screenId===layer.screenId} onClick={()=>choose({type:'floor',key:layer.screenId})}>{layer.label}</button>;
  })}</div>;
  // Selection only decorates the existing box, including a shared pin.
  // A selected device inside a collapsed room needs its own hit target.
  // Keep the rest of the layout fixed, including neighbouring pin positions.
  const first=selected&&symbols.find(item=>item.equipmentId===selected&&layout.dense.has(item.roomKey)&&(!onlyIssues||item.priority<3));
  const point=first&&frame.points.get('device:'+first.key);
  const extra=point&&{first,key:'selected:'+first.key,items:[first],count:1,point,
    x:Math.max(24,Math.min(frame.width-24,point.x)),y:Math.max(22,Math.min(frame.height-22,point.y-21))};
  const chosen=extra||selected&&layout.placed.find(box=>box.items?.some(item=>item.equipmentId===selected));
  const detail=open||layout.placed.find(box=>box.items&&box.key===hover)||chosen;
  return <div className="floor3d-labels">
    {layout.placed.map(box=>box.room?<RoomLabel key={box.key} {...{box,showNames,focused,choose}}/>:
      <DevicePin key={box.key} chosenId={box===chosen?selected:''} {...{box,choose,inspect}} toggle={(key,trigger)=>setPicker({key,trigger})}/>)}
    {extra&&<DevicePin box={extra} chosenId={selected} {...{choose,inspect}}/>}
    {detail&&<DeviceDetail box={detail} {...{selected,frame,choose}} open={!!open} close={restore=>{
      if(restore)picker?.trigger.focus({preventScroll:true});setPicker(null);
    }}/>}
  </div>;
}
