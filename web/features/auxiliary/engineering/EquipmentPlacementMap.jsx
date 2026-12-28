import React,{useEffect,useMemo,useRef,useState} from 'react';
import {CornersOut,Minus,Plus} from '@phosphor-icons/react';
import {Dialog} from '../../../shared/ui/engineering-ui.jsx';
import {Tooltip} from '../../../shared/ui/Tooltip.jsx';
import {auxiliaryMarkerSize} from '../../screens/engineering/cad-engineering.mjs';
import {SceneSvg} from '../../screens/SceneSvg.jsx';
import {isPdfOutlineBackground} from '../../screens/cad-background.mjs';
import {EquipmentMapIcon} from '../EquipmentMapIcon.jsx';
import {auxiliaryAsset} from '../native-assets.mjs';
import {moduleDrawingViewport} from '../location-model.mjs';
import {locationDevicePresentation,locationMarkers} from '../location-presentation.mjs';
import {locationRoomLabels} from '../overview-room-markers.mjs';
import {moduleRoomLayout} from '../module-location-rooms.mjs';
import {useLocationMapNavigation} from '../use-location-map-navigation.mjs';

const clamp=(n,max)=>Math.max(0,Math.min(n,max));
export function EquipmentPlacementMap({loc:l,deviceId,visibleIds,canDrop,canDrag,onSelect,children}){
 const {scene,markerModels}=l,canvas=useRef(null),drag=useRef(null),moved=useRef(false);
 const [size,setSize]=useState({width:640,height:400}),[preview,setPreview]=useState(null);
 const [choices,setChoices]=useState(null),[labels,setLabels]=useState(false),[onlySelected,setOnlySelected]=useState(false);
 useEffect(()=>{
  const element=canvas.current;
  const update=()=>{if(element.clientWidth&&element.clientHeight)setSize({width:element.clientWidth,height:element.clientHeight});};
  const observer=new ResizeObserver(update);observer.observe(element);update();
  return()=>observer.disconnect();
 },[]);
 const background=useMemo(()=>({...scene,elements:scene.elements.filter(e=>!e.equipmentId)}),[scene]);
 const fitted=useMemo(()=>moduleDrawingViewport(scene,size,scene.height,true),[scene,size]);
 const nav=useLocationMapNavigation(canvas,fitted,size,{enabled:true,scope:scene.screenId,iconDrag:drag});
 const {frame,zoom,scale=1}=nav;
 const left=(size.width-frame.width*zoom)/2-frame.x*zoom,top=(size.height-frame.height*zoom)/2-frame.y*zoom;
 const all=useMemo(()=>locationMarkers(scene,l.directory.equipment).flatMap(marker=>{
  const device=markerModels.get(marker.equipmentId);
  return device?[{marker,device,view:locationDevicePresentation(device)}]:[];
 }),[scene,l.directory,markerModels]);
 const selected=all.find(m=>m.marker.equipmentId===deviceId)?.marker;
 const roomLabels=useMemo(()=>locationRoomLabels(scene),[scene]);
 // Use the monitoring map's symbol layout, including draft points that do not yet have a room.
 const {individuals,typeGroups,count}=useMemo(()=>{
  const members=all.filter(({device})=>device.id===deviceId||(!onlySelected&&visibleIds.has(device.id)));
  return {...moduleRoomLayout([{key:'placement',members}],fitted.frame,zoom,deviceId,roomLabels,labels),
   count:new Set(members.map(({device})=>device.id)).size};
 },[all,deviceId,onlySelected,visibleIds,fitted.frame,zoom,roomLabels,labels]);
 useEffect(()=>{nav.reveal(selected);},[deviceId,selected?.x,selected?.y]);
 function start(event,marker){
  event.stopPropagation();
  moved.current=false;
  if(!event.isPrimary||event.button!==0||!canDrag(marker.equipmentId))return;
  const target=event.currentTarget,rect=canvas.current.getBoundingClientRect();
  target.setPointerCapture(event.pointerId);
  drag.current={pointer:event.pointerId,marker,scene,x:event.clientX,y:event.clientY,
   dx:size.width/(rect.width*zoom),dy:size.height/(rect.height*zoom)};
 }
 function move(event,finish=false){
  const d=drag.current;
  if(!d){if(finish)nav.finishPan(event);else nav.movePan(event);return;}
  if(d.pointer!==event.pointerId)return;
  const {marker}=d,dx=event.clientX-d.x,dy=event.clientY-d.y;
  if(finish){drag.current=null;setPreview(null);}
  if(d.scene!==scene||!canDrag(marker.equipmentId)||Math.hypot(dx,dy)<4){setPreview(null);return;}
  const a=scene.elements.find(e=>e.equipmentId===marker.equipmentId);
  const x=clamp(a.x+dx*d.dx,scene.width-a.width),y=clamp(a.y+dy*d.dy,scene.height-a.height);
  if(finish){moved.current=true;l.place(marker.equipmentId,{x,y});}
  else setPreview({key:marker.key,x:marker.x+x-a.x,y:marker.y+y-a.y});
 }
 function cancel(event){
  nav.stopPan(event);
  if(event&&drag.current?.pointer!==event.pointerId)return;
  drag.current=null;setPreview(null);
 }
 function drop(event){
  if(nav.consumePanClick()||!canDrop||event.target.closest('button'))return;
  const rect=canvas.current.getBoundingClientRect();
  const x=((event.clientX-rect.left)*size.width/rect.width-left)/zoom;
  const y=((event.clientY-rect.top)*size.height/rect.height-top)/zoom;
  if(x<0||y<0||x>scene.width||y>scene.height)return;
  // The pointer targets the visible centre. The scene stores the top left.
  const a=scene.elements.find(e=>e.equipmentId===deviceId);
  const width=a?.width??auxiliaryMarkerSize,height=a?.height??auxiliaryMarkerSize;
  const offsetX=a&&selected?selected.x-a.x:width/2,offsetY=a&&selected?selected.y-a.y:height/2;
  l.place(deviceId,{x:clamp(x-offsetX,scene.width-width),y:clamp(y-offsetY,scene.height-height)});
 }
 const drawing=useMemo(()=><SceneSvg scene={background} zoom={zoom} cadOutlineOnly={isPdfOutlineBackground(scene.cadBackground)}/>,[background,zoom]);
 return <>
  <div className="ae-map-toolbar">{children}
   <span className="ae-map-count">显示 {count} / 本图 {l.located.size} 台</span>
   <label><input type="checkbox" checked={onlySelected} onChange={e=>setOnlySelected(e.target.checked)}/>仅看所选</label>
   <label><input type="checkbox" checked={labels} onChange={e=>setLabels(e.target.checked)}/>显示编号</label>
   <div className="ae-map-zoom" role="group" aria-label="底图缩放" title="滚轮缩放，放大后可拖动空白处平移">
    <button type="button" aria-label="缩小" disabled={!nav.zoomed} onClick={()=>nav.zoomBy(1/1.4)}><Minus/></button>
    <button type="button" title="适应画面" onClick={nav.reset}><CornersOut/>{nav.zoomed?Math.round(scale*100)+'%':'适应画面'}</button>
    <button type="button" aria-label="放大" disabled={scale>=5} onClick={()=>nav.zoomBy(1.4)}><Plus/></button>
   </div>
  </div>
  <div className="ae-map-canvas" ref={canvas} role="group" aria-label={scene.name+'设备位置图'}
   data-cad-outline={isPdfOutlineBackground(scene.cadBackground)} data-cursor={preview||nav.panning?'grabbing':canDrop?'crosshair':nav.zoomed?'grab':'default'}
   onPointerDown={nav.startPan} onPointerMove={e=>move(e)} onPointerUp={e=>move(e,true)} onPointerCancel={cancel} onLostPointerCapture={cancel}
   onClick={drop} onKeyDown={e=>{if(e.key==='Escape')cancel();}}>
   <div className="ae-map-drawing" style={{left,top,width:scene.width*zoom,height:scene.height*zoom}}>{drawing}</div>
   {typeGroups.map(({key,room,x,y,width})=><div key={key} className="ae-map-cluster" style={{left:left+x*zoom,top:top+y*zoom,width}}>
    {room.types.map(type=>{
     const ids=type.members.map(({device})=>device.id),single=ids.length===1;
     const title=single?type.members[0].device.name:type.label+' · '+ids.length+' 台';
     return <Tooltip key={type.key} asChild dismissOnPointerDown placement="top" content={title}>
      <button type="button" aria-label={title} aria-haspopup={single?undefined:'dialog'}
       onPointerDown={e=>e.stopPropagation()} onClick={()=>single?onSelect(ids[0]):setChoices({title,ids})}>
       <img src={auxiliaryAsset(type.icon+'.svg')} alt="" draggable={false}/>{!single&&<span>×{ids.length}</span>}
      </button>
     </Tooltip>;
    })}
   </div>)}
   {individuals.map(marker=>{
    const id=marker.equipmentId,model=markerModels.get(id),view=locationDevicePresentation(model);
    const chosen=marker===selected,moving=preview?.key===marker.key,point=moving?preview:marker;
    const provisional=marker.placementStatus==='provisional',title=model.name+(provisional?' · 待复核':'');
    const x=left+point.x*zoom,y=top+point.y*zoom;
    return <div className="ae-map-anchor" key={marker.key} style={{left:x,top:y}} data-active={moving?'moving':chosen?'chosen':undefined}>
     <Tooltip asChild dismissOnPointerDown placement="top" content={!preview&&title}>
      <button type="button" className="ae-marker" data-equipment-id={id} data-placement-status={marker.placementStatus}
       aria-label={title} aria-pressed={chosen} onPointerDown={e=>start(e,marker)}
       onClick={e=>{if(!e.detail||!moved.current)onSelect(id);}}
       style={{cursor:moving?'grabbing':canDrag(id)?'grab':'pointer'}}>
       <EquipmentMapIcon view={view} compact/>
       {labels&&<span className="ae-marker-code" title={marker.label||view.code}>{marker.label||view.code}</span>}
      </button>
     </Tooltip>
    </div>;
   })}
  </div>
  {choices&&<Dialog title={choices.title} className="ae-map-dialog" onClose={()=>setChoices(null)}>
   {choices.ids.map(id=><button type="button" key={id} aria-pressed={id===deviceId} onClick={()=>{setChoices(null);onSelect(id);}}>{markerModels.get(id).name}</button>)}
  </Dialog>}
 </>;
}
