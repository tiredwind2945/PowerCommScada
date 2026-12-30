import React,{useEffect,useMemo,useRef,useState} from 'react';
import {Cube} from '@phosphor-icons/react';
import {stationDevices,stationLayout} from './station-layout.mjs';
import {DeviceModels} from './DeviceModels.jsx';
import {SpatialView} from './SpatialView.jsx';
import {readSite,siteCoordinates} from './site-model.mjs';
import {SiteCanvas} from './SiteCanvas.jsx';
import {siteProjection} from './live.mjs';

function PublishedSite({projectId,revisionId,context,snapshot,onReturn,onSiteDevices,onOpenDevice,onSessionExpired}){
  const {stationId}=context;
  const [loaded,setLoaded]=useState(null),[error,setError]=useState(''),[request,setRequest]=useState(0);
  const [chosen,setChosen]=useState(context.siteTarget||''),[probe,setProbe]=useState(null);
  const [zone,setZone]=useState('');
  const expired=useRef(onSessionExpired);expired.current=onSessionExpired;
  function invalidate(reason){
    setLoaded(null);setProbe(null);setChosen('');setZone('');
    if(reason.status===401)expired.current?.();
    setError(reason.status===403?'当前账号无权读取本站现场模型。':
      reason.status===401?'登录已失效。':[404,409,410,412].includes(reason.status)?
        '现场模型已变化或不再可用，请重新读取。':reason.message||'现场模型读取失败，请重试。');
  }
  useEffect(()=>{
    const abort=new AbortController(),{signal}=abort;
    setLoaded(null);setError('');setProbe(null);setChosen(context.siteTarget||'');setZone('');
    readSite({projectId,revisionId,stationId,signal,published:true}).then(result=>{
      if(!signal.aborted)setLoaded(result);
    }).catch(reason=>{
      if(!signal.aborted)invalidate(reason);
    });
    return ()=>abort.abort();
  },[projectId,revisionId,stationId,request]);
  const model=loaded?.model;
  const zones=model?.zones||[];
  const asset=zone?zones.find(item=>item.id===zone):model;
  const markers=useMemo(()=>siteProjection(snapshot,context,model),[snapshot,context,model]);
  const selected=markers.find(m=>m.id===chosen);
  const ids=JSON.stringify(markers.map(m=>m.id));
  useEffect(()=>{
    const list=JSON.parse(ids);
    onSiteDevices(stationId,list);
    return ()=>onSiteDevices(stationId,null);
  },[stationId,ids,onSiteDevices]);
  const point=selected?.point||probe;
  const position=point&&model&&siteCoordinates(model.calibration,point);
  const select=id=>{setChosen(id);setProbe(null);};
  return <section className="aux-spatial aux-site-runtime" aria-label="现场模型">
    <header>
      <button type="button" className="button" onClick={onReturn}><Cube size={16}/>返回三维站区</button>
      <span className="spatial-kind">{model?model.name+' · 已发布':'现场模型'}</span>
      {zones.length>0&&<select className="filter-select site-zone" aria-label="选择现场分区" value={zone}
        onChange={event=>{setZone(event.target.value);setProbe(null);}}>
        <option value="">全站</option>
        {zones.map(item=><option key={item.id} value={item.id}>{item.name}</option>)}
      </select>}
      {model&&<span className="muted">已标定 · {markers.length} 台设备</span>}
      <button type="button" className="button" disabled={!loaded&&!error} onClick={()=>setRequest(n=>n+1)}>重新读取</button>
    </header>
    <div className="spatial-stage">
      {asset?<SiteCanvas key={zone} asset={asset} markers={markers} selectedId={selected?.id} revealSelection onInvalid={invalidate}
        onSelect={select} onPick={point=>{setChosen('');setProbe(point);}}/>:
        <p className="site-state" role="status">{error||(loaded?'本站尚未发布现场模型。可在工程配置的设备配置页导入并标定。':'正在核对已发布模型…')}</p>}
    </div>
    {model&&<footer>
      <select className="filter-select site-select" aria-label="定位现场设备" value={selected?.id||''} onChange={e=>select(e.target.value)}>
        <option value="">选择现场设备</option>
        {markers.map(item=><option key={item.id} value={item.id}>{item.label}</option>)}
      </select>
      <div className="site-info">{selected?.status||(!position&&'点选模型表面查看现场坐标')}
        {position&&<span>东 {position[0].toFixed(3)}　北 {position[1].toFixed(3)}　高 {position[2].toFixed(3)} m</span>}
      </div>
      {selected&&<>
        <button type="button" className="link-button" data-show-in-list={selected.id}>设备列表</button>
        <button type="button" className="button" onClick={()=>onOpenDevice(selected.id)}>设备详情</button>
      </>}
    </footer>}
  </section>;
}

// The built-in and engineering-supplied models never share an instance
// namespace, a renderer, a download URL, or a set of device associations.
export function SpatialHost(props){
  const [site,setSite]=useState(!!props.context.siteTarget);
  const [available,setAvailable]=useState(false);
  const {kind,projectId,revisionId,context:{stationId},entries,areas}=props;
  useEffect(()=>{
    if(kind!=='overview'||site)return;
    const abort=new AbortController();
    readSite({projectId,revisionId,stationId,signal:abort.signal,published:true})
      .then(result=>{if(!abort.signal.aborted)setAvailable(!!result.model);})
      .catch(error=>{if(!abort.signal.aborted){setAvailable(false);if(error.status===401)props.onSessionExpired?.();}});
    return ()=>abort.abort();
  },[kind,projectId,revisionId,stationId,site]);
  if(props.kind!=='overview')return <DeviceModels {...props}/>;
  if(site)return <PublishedSite key={JSON.stringify([props.projectId,props.revisionId,props.context?.stationId,props.context?.reload])}
    {...props} onReturn={()=>setSite(false)}/>;
  const onSite=available?()=>setSite(true):null;
  // Floor plans describe the control building, not the surrounding switchyard.
  const devices=stationLayout(entries,areas,stationId,projectId)?stationDevices(props.snapshot,props.context):null;
  return <SpatialView {...props} onSite={onSite} buildingDevices={devices}/>;
}
