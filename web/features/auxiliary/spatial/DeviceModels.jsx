import React,{useEffect,useMemo,useRef,useState} from 'react';
import {ArrowsOutSimple,CaretLeft,CaretRight,Cube} from '@phosphor-icons/react';
import {sceneModel} from './scene-placements.mjs';
import {deviceDrawing,selectedPage} from './device-models.mjs';
import {SpatialView} from './SpatialView.jsx';

const capacity=6;
function ModelGrid({items,selected,catalog,context,onSelectDevice,onClose,onFailure}){
  const [page,setPage]=useState(()=>selectedPage(items,selected,capacity)??0),[ready,setReady]=useState(false);
  const canvas=useRef(null),viewer=useRef(null),press=useRef(null),callbacks=useRef({});
  callbacks.current={onFailure};
  const pages=Math.ceil(items.length/capacity),index=Math.min(pages-1,page);
  const selectedIndex=selectedPage(items,selected,capacity);
  useEffect(()=>{if(selectedIndex!==null)setPage(selectedIndex);},[selectedIndex,context.focus]);
  const drawing=catalog?.status==='ready'&&deviceDrawing(catalog.entries,context.stationId,selected);
  const devices=items.slice(index*capacity,(index+1)*capacity);
  const kinds=JSON.stringify(devices.map(d=>d.model));
  useEffect(()=>{
    const controller=new AbortController(),{signal}=controller;
    function fail(){if(!signal.aborted)callbacks.current.onFailure('三维设备模型不可用，已返回设备列表。');}
    import('./model-grid.mjs').then(({mountModelGrid})=>mountModelGrid(canvas.current,signal,fail))
      .then(grid=>{if(!signal.aborted){viewer.current=grid;setReady(true);}}).catch(fail);
    return ()=>{controller.abort();viewer.current=null;};
  },[]);
  useEffect(()=>{if(ready)viewer.current.update(JSON.parse(kinds));},[ready,kinds]);
  function choose(event){
    const start=press.current;press.current=null;
    if(!start||start.id!==event.pointerId||Math.hypot(event.clientX-start.x,event.clientY-start.y)>4)return;
    const rect=canvas.current.getBoundingClientRect();
    const x=(event.clientX-rect.left)/rect.width,y=(event.clientY-rect.top)/rect.height;
    if(x<0||y<0||x>=1||y>=1)return;
    const cols=Math.min(3,devices.length);
    const device=devices[Math.floor(x*cols)+cols*Math.floor(y*(devices.length<=3?1:2))];
    if(device)onSelectDevice(device.id);
  }
  return <section className="aux-spatial" aria-label="设备模型预览">
    <header>
      <span className="spatial-kind">设备模型 · 外形示意</span>
      <button type="button" className="button site-link" onClick={onClose}><Cube size={16}/>场景示意</button>
      {drawing&&<button type="button" className="link-button" data-locate-floor={selected}>定位到 {drawing.name}</button>}
      <button type="button" className="link-button" data-spatial-open="overview">返回三维站区</button>
      <div className="spatial-tools">
        {pages>1&&<>
          <button type="button" className="button" aria-label="上一组设备" disabled={!index} onClick={()=>setPage(index-1)}><CaretLeft/></button>
          <span className="model-page">{index+1} / {pages}</span>
          <button type="button" className="button" aria-label="下一组设备" disabled={index+1>=pages} onClick={()=>setPage(index+1)}><CaretRight/></button>
        </>}
        <button type="button" className="button" aria-label="恢复模型视角" disabled={!ready} onClick={()=>viewer.current.reset()}><ArrowsOutSimple size={17}/></button>
      </div>
    </header>
    <div className="spatial-stage">
      <canvas ref={canvas} aria-label="设备模型，拖动旋转，滚轮缩放，点击选择"
        onPointerDown={e=>{press.current=e.isPrimary&&e.button===0?{id:e.pointerId,x:e.clientX,y:e.clientY}:null;}}
        onPointerUp={choose} onPointerCancel={()=>{press.current=null;}}/>
      {!ready&&<span role="status">正在加载设备模型…</span>}
      <div className="model-grid" style={{gridTemplateColumns:'repeat('+Math.min(3,devices.length)+',1fr)'}}>
        {devices.map(d=>{
          const drawing=deviceDrawing(catalog?.entries||[],context.stationId,d.id);
          const location=catalog?.status!=='ready'?'位置待核对':drawing?drawing.name:'未定位';
          return <div key={d.id} className="model-cell" data-selected={d.id===selected}>
            <button type="button" aria-pressed={d.id===selected} data-model={d.model} data-equipment-id={d.id}
              onClick={()=>onSelectDevice(d.id)}>
              <strong>{d.name}</strong><span>{location} · {d.statusLabel}</span>
            </button>
          </div>;
        })}
      </div>
    </div>
  </section>;
}

export function DeviceModels(props){
  const {context,snapshot}=props;
  const [show,setShow]=useState(false);
  const items=useMemo(()=>{
    const visible=new Set(context.equipmentIds);
    const enabled=new Set(snapshot.sites[context.stationId]?.modules);
    return snapshot.devices.filter(d=>d.stationId===context.stationId&&enabled.has(d.module)&&visible.has(d.id))
      .map(d=>({id:d.id,name:d.name,statusLabel:d.statusLabel,model:sceneModel(d)})).filter(d=>d.model);
  },[snapshot,context]);
  const selected=context.selectedEquipmentId;
  const canPreview=items.length>0&&(!selected||items.some(d=>d.id===selected));
  useEffect(()=>{if(!canPreview)setShow(false);},[canPreview]);
  if(canPreview&&show)return <ModelGrid {...props} items={items} selected={selected}
    onClose={()=>setShow(false)}/>;
  return <SpatialView {...props} key={!!items.length} loadDevices={!!items.length}
    onModels={canPreview?()=>setShow(true):null}/>;
}
