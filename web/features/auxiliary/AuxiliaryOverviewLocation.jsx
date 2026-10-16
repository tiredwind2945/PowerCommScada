import React,{useEffect,useMemo,useRef,useState} from 'react';
import {createPortal} from 'react-dom';
import {createScreenClient} from '../screens/client.mjs';
import {loadLocationCatalog} from './location-model.mjs';
import {overviewLocations} from './overview-locations.mjs';
import {floorArtwork} from './floor-artwork.mjs';
import {AuxiliaryLocation} from './AuxiliaryLocation.jsx';

export function AuxiliaryOverviewLocation({host,projectId,revisionId,devices,models,readings,context,onChoices,onPoints,onSelectDevice,onSessionExpired,onLocationChange}){
  const [loaded,setLoaded]=useState(null),[message,setMessage]=useState('正在读取已发布楼层…');
  const callbacks=useRef({});callbacks.current={onChoices,onSessionExpired};
  const scope=JSON.stringify([projectId,revisionId,context?.reload||0]);
  useEffect(()=>{
    let stopped=false;const controller=new AbortController();setLoaded(null);setMessage('正在读取已发布楼层…');
    void loadLocationCatalog(createScreenClient({projectId}),revisionId,controller.signal,{retainScenes:true}).then(entries=>{
      if(!stopped){setLoaded({scope,entries});setMessage('尚未配置当前站点的已发布位置图。');}
    }).catch(error=>{if(!stopped){setLoaded(null);setMessage(error.message);if(error.status===401)callbacks.current.onSessionExpired?.();}});
    return()=>{stopped=true;controller.abort();};
  },[scope]);
  const contextKey=JSON.stringify([context?.stationId,context?.equipmentIds]);
  const groups=useMemo(()=>overviewLocations(loaded?.scope===scope?loaded.entries:[],devices,context,floorArtwork),[loaded,scope,devices,contextKey]);
  useEffect(()=>{callbacks.current.onChoices?.(groups.map(group=>({id:group.id,label:group.label,disabled:group.overBudget})));},[groups]);
  const selected=groups.find(group=>group.id===context?.overviewScope);
  if(!host)return null;
  if(!selected||selected.overBudget)return createPortal(<p className="empty" role="status">{selected?.overBudget?'此楼层超过总览128点预算，请按模块查看。':message}</p>,host);
  return createPortal(<AuxiliaryLocation projectId={projectId} revisionId={revisionId} devices={devices} models={models} readings={readings} context={context} overviewGroup={selected} onPoints={onPoints} onSelectDevice={onSelectDevice} onSessionExpired={onSessionExpired} onLocationChange={onLocationChange}/>,host);
}
