import React,{Children,cloneElement,useCallback,useEffect,useId,useLayoutEffect,useRef,useState} from 'react';
import {createPortal} from 'react-dom';
import {Info} from '@phosphor-icons/react';
import './tooltip.css';

// One non-interactive description for mouse, keyboard and touch. Actions keep their native events.
export function Tooltip({content,children,toggleOnClick=false,className='',placement='bottom',asChild=false,dismissOnPointerDown=false,containWithin}){
 const child=Children.only(children),id=useId(),anchor=useRef(null),popup=useRef(null),pinned=useRef(false),timer=useRef(null);
 const [open,setOpen]=useState(false),[position,setPosition]=useState(null);
 const disabled=!!child.props.disabled;
 const childRef=child.props.ref;
 const setAnchor=useCallback(node=>{
  anchor.current=node;
  if(typeof childRef==='function'){
   const cleanup=childRef(node);
   if(typeof cleanup==='function')return()=>{anchor.current=null;cleanup();};
  }else if(childRef)childRef.current=node;
 },[childRef]);
 const cancelClose=()=>clearTimeout(timer.current);
 const close=()=>{cancelClose();pinned.current=false;setOpen(false);};
 const show=()=>{if(content){cancelClose();setOpen(true);}};
 const leave=()=>{if(!content)return;cancelClose();timer.current=setTimeout(()=>{if(!pinned.current&&!anchor.current?.contains(document.activeElement))setOpen(false);},120);};
 useEffect(()=>()=>clearTimeout(timer.current),[]);
 useEffect(()=>{
  if(!open||!content)return;
  const outside=event=>{if(!anchor.current?.contains(event.target)&&!popup.current?.contains(event.target))close();};
  const escape=event=>{if(event.key==='Escape'){event.preventDefault();event.stopPropagation();close();}};
  document.addEventListener('pointerdown',outside,true);document.addEventListener('keydown',escape,true);
  return()=>{document.removeEventListener('pointerdown',outside,true);document.removeEventListener('keydown',escape,true);};
 },[open,content]);
 useLayoutEffect(()=>{
  if(!open||!content)return;
  const container=containWithin?anchor.current?.closest(containWithin):null;
  const update=()=>{
   if(!anchor.current||!popup.current)return;
   const a=anchor.current.getBoundingClientRect(),tip=popup.current,view=anchor.current.ownerDocument.defaultView;
   const bounds=container?.getBoundingClientRect();
   const leftEdge=Math.max(8,(bounds?.left??0)+8),rightEdge=Math.min(view.innerWidth-8,(bounds?.right??view.innerWidth)-8);
   const topEdge=Math.max(8,(bounds?.top??0)+8),bottomEdge=Math.min(view.innerHeight-8,(bounds?.bottom??view.innerHeight)-8);
   if(rightEdge<=leftEdge||bottomEdge<=topEdge){setPosition(null);return;}
   const scale=tip.currentCSSZoom||tip.getBoundingClientRect().width/tip.offsetWidth||1;
   tip.style.maxWidth=Math.min(320,(rightEdge-leftEdge)/scale)+'px';
   tip.style.maxHeight=(bottomEdge-topEdge)/scale+'px';
   const b=tip.getBoundingClientRect(),left=Math.max(leftEdge,Math.min(a.left+(a.width-b.width)/2,rightEdge-b.width));
   const below=a.bottom+8,above=a.top-b.height-8;
   const preferredTop=placement==='top'&&above>=topEdge?above:below+b.height<=bottomEdge?below:above;
   const top=Math.max(topEdge,Math.min(preferredTop,bottomEdge-b.height));
   const next={left:left/scale,top:top/scale};setPosition(old=>old?.left===next.left&&old?.top===next.top?old:next);
  };
  update();window.addEventListener('resize',update);window.addEventListener('scroll',update,true);
  const observer=new ResizeObserver(update);observer.observe(anchor.current);observer.observe(popup.current);
  if(container)observer.observe(container);
  return()=>{window.removeEventListener('resize',update);window.removeEventListener('scroll',update,true);observer.disconnect();};
 },[open,content,placement,containWithin]);
 const described=[child.props['aria-describedby'],open&&content?id:null].filter(Boolean).join(' ')||undefined;
 const events={
  onPointerEnter:e=>{if(e.pointerType!=='touch')show();},onPointerLeave:leave,
  onFocusCapture:show,onBlurCapture:e=>{if(!e.currentTarget.contains(e.relatedTarget))close();},
  onPointerDown:e=>{if(dismissOnPointerDown)close();else if(e.pointerType==='touch'&&!toggleOnClick)show();},
  onClickCapture:()=>{if(toggleOnClick){cancelClose();pinned.current=!pinned.current;setOpen(pinned.current);}}
 };
 const tip=open&&content&&createPortal(<span ref={popup} id={id} role="tooltip" className="pc-tooltip" style={{left:position?.left||0,top:position?.top||0,visibility:position?'visible':'hidden'}} onPointerEnter={cancelClose} onPointerLeave={leave}>{content}</span>,anchor.current?.closest('dialog[open]')||document.body);
 // Absolute map buttons must stay direct children of their coordinate surface.
 // Preserve the child's handlers and ref; disabled controls keep the focusable wrapper.
 if(asChild&&!disabled)return <>{cloneElement(child,{ref:setAnchor,'aria-describedby':described,
  className:[child.props.className,className].filter(Boolean).join(' '),
  ...Object.fromEntries(Object.entries(events).map(([name,handler])=>[name,e=>{child.props[name]?.(e);handler(e);}]))})}{tip}</>;
 return <span ref={anchor} className={`pc-tooltip-anchor ${className}`} data-disabled={disabled||undefined}
  tabIndex={disabled&&content?0:undefined} role={disabled&&content?'group':undefined} aria-label={disabled?child.props['aria-label']:undefined} aria-describedby={disabled&&open&&content?id:undefined} {...events}>
  {cloneElement(child,{'aria-describedby':described})}{tip}
 </span>;
}
export function IconButton({label,icon,help,disabled=false,className='',...props}){
 return <Tooltip content={help||label}><button {...props} type={props.type||'button'} className={`pc-control pc-control--icon ${className}`} aria-label={label} disabled={disabled}>{icon}</button></Tooltip>;
}
export function HelpTooltip({label='帮助',content}){
 return <Tooltip content={content} toggleOnClick><button type="button" className="pc-control pc-control--icon pc-tooltip-help" aria-label={label}><Info size={18} aria-hidden="true"/></button></Tooltip>;
}
