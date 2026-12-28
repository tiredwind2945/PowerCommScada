import {useEffect,useRef,useState} from 'react';

const clamp=(value,min,max)=>Math.max(min,Math.min(max,value));

function canvasViewport(fitted,size,camera){
  const scale=camera?.scale||1,zoom=fitted.zoom*scale;
  const fullWidth=size.width/fitted.zoom,fullHeight=size.height/fitted.zoom;
  const centerX=fitted.frame.x+fitted.frame.width/2,centerY=fitted.frame.y+fitted.frame.height/2;
  const left=centerX-fullWidth/2,top=centerY-fullHeight/2;
  const width=size.width/zoom,height=size.height/zoom;
  const x=clamp((camera?.x??centerX)-width/2,left,left+fullWidth-width);
  const y=clamp((camera?.y??centerY)-height/2,top,top+fullHeight-height);
  return {frame:{x,y,width,height},zoom,scale};
}

export function useLocationMapNavigation(canvas,fitted,size,{enabled,scope,iconDrag}){
  const [camera,setCamera]=useState(null),[panning,setPanning]=useState(false);
  const pan=useRef(null),draggedBackground=useRef(false),config=useRef(null);
  config.current={fitted,size};

  useEffect(()=>{
    const element=canvas.current;
    if(!enabled||!element)return;
    function wheel(event){
      if(!event.deltaY||event.ctrlKey||event.metaKey)return;
      event.preventDefault();
      if(iconDrag?.current||pan.current)return;
      const {fitted,size}=config.current;
      const rect=element.getBoundingClientRect();
      if(!fitted.frame||!(rect.width>0&&rect.height>0))return;
      const pointerX=(event.clientX-rect.left)*size.width/rect.width;
      const pointerY=(event.clientY-rect.top)*size.height/rect.height;
      const delta=event.deltaY*(event.deltaMode===1?16:event.deltaMode===2?size.height:1);
      setCamera(previous=>{
        const current=canvasViewport(fitted,size,previous);
        const scale=clamp(current.scale*Math.exp(-clamp(delta,-600,600)*.002),1,5);
        if(scale===current.scale)return previous;
        if(scale===1)return null;
        const zoom=fitted.zoom*scale;
        // Keep the world point under the cursor at the same screen position.
        return {scale,
          x:current.frame.x+pointerX/current.zoom+(size.width/2-pointerX)/zoom,
          y:current.frame.y+pointerY/current.zoom+(size.height/2-pointerY)/zoom};
      });
    }
    element.addEventListener('wheel',wheel,{passive:false});
    return()=>element.removeEventListener('wheel',wheel);
  },[canvas,enabled,iconDrag]);

  function stopPan(event){
    const drag=pan.current;
    if(!drag||(event&&event.pointerId!==drag.id))return;
    pan.current=null;
    if(drag.target.hasPointerCapture(drag.id))drag.target.releasePointerCapture(drag.id);
    setPanning(false);
  }
  function reset(){
    stopPan();
    draggedBackground.current=false;
    setCamera(null);
  }
  useEffect(()=>{reset();},[scope,enabled]);

  const zoomed=enabled&&!!camera;
  const viewport=zoomed?canvasViewport(fitted,size,camera):fitted;
  function zoomBy(factor){
    if(!enabled||iconDrag?.current||pan.current)return;
    const {frame,scale=1}=viewport,next=clamp(scale*factor,1,5);
    setCamera(next===1?null:{scale:next,x:frame.x+frame.width/2,y:frame.y+frame.height/2});
  }
  function reveal(point){
    if(!zoomed||!point)return;
    const {frame,zoom}=viewport,margin=20/zoom;
    if(point.x<frame.x+margin||point.x>frame.x+frame.width-margin||
       point.y<frame.y+margin||point.y>frame.y+frame.height-margin)
      setCamera({scale:viewport.scale,x:point.x,y:point.y});
  }
  function startPan(event){
    if(!event.isPrimary||event.button!==0||pan.current)return;
    draggedBackground.current=false;
    if(!zoomed)return;
    const rect=canvas.current.getBoundingClientRect();
    if(!(rect.width>0&&rect.height>0))return;
    const target=event.currentTarget;
    target.setPointerCapture(event.pointerId);
    const {frame,zoom,scale}=viewport;
    pan.current={target,id:event.pointerId,startX:event.clientX,startY:event.clientY,scale,
      x:frame.x+frame.width/2,y:frame.y+frame.height/2,stepX:size.width/(rect.width*zoom),stepY:size.height/(rect.height*zoom)};
  }
  function movePan(event){
    const drag=pan.current;
    if(!drag||event.pointerId!==drag.id)return;
    const dx=event.clientX-drag.startX,dy=event.clientY-drag.startY;
    if(!draggedBackground.current){
      if(Math.hypot(dx,dy)<4)return;
      draggedBackground.current=true;
      setPanning(true);
    }
    setCamera({scale:drag.scale,x:drag.x-dx*drag.stepX,y:drag.y-dy*drag.stepY});
  }
  function finishPan(event){movePan(event);stopPan(event);}
  function consumePanClick(){
    const wasDrag=draggedBackground.current;
    draggedBackground.current=false;
    return wasDrag;
  }
  return {...viewport,zoomed,panning,reset,zoomBy,reveal,startPan,movePan,finishPan,stopPan,consumePanClick};
}
