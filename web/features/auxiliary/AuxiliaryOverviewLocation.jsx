import React,{useEffect,useMemo,useRef,useState} from 'react';
import {createPortal} from 'react-dom';
import {createAuxiliaryLocationClient} from '../screens/client.mjs';
import {loadFloorCatalog} from './sf6-reference.mjs';
import {overviewLocations} from './overview-locations.mjs';
import {stationLayout} from './spatial/station-layout.mjs';
import {floorArtwork} from './floor-artwork.mjs';
import {AuxiliaryLocation} from './AuxiliaryLocation.jsx';

export function AuxiliaryOverviewLocation({host,renderSpatial,floorDisplay,directoryControls,projectId,revisionId,devices,areas,models,readings,context,onChoices,onCatalog,onPoints,onSelectDevice,onClearDevice,onSessionExpired,onLocationChange,onChooseFloor,preview=false}){
  const [loaded,setLoaded]=useState(null),[message,setMessage]=useState('正在读取已发布楼层…');
  const callbacks=useRef({});callbacks.current={onChoices,onCatalog,onSessionExpired};
  const scope=JSON.stringify([projectId,revisionId,preview,context?.reload||0]);
  useEffect(()=>{
    let stopped=false;const controller=new AbortController();setLoaded(null);setMessage(preview?'正在读取草稿楼层…':'正在读取已发布楼层…');
    void loadFloorCatalog(createAuxiliaryLocationClient({projectId,revisionId}),revisionId,controller.signal,{retainScenes:true,published:!preview}).then(entries=>{
      if(!stopped){setLoaded({scope,entries});setMessage(preview?'尚未配置当前草稿的位置图。':'尚未配置当前站点的已发布位置图。');}
    }).catch(error=>{if(!stopped){setLoaded({scope,entries:[],failed:true});setMessage(error.message);if(error.status===401)callbacks.current.onSessionExpired?.();}});
    return()=>{stopped=true;controller.abort();};
  },[scope]);
  const contextKey=JSON.stringify([context?.stationId,context?.equipmentIds]);
  useEffect(()=>{const current=loaded?.scope===scope?loaded:null;const integrated=current&&!preview?Array.from(new Set(current.entries.map(e=>e.stationId).filter(Boolean)))
    .filter(id=>stationLayout(current.entries,areas,id,projectId)):[];
    callbacks.current.onCatalog?.({projectId,revisionId,integrated,status:current?(current.failed?'error':'ready'):'loading',entries:current?current.entries.map(({scene,backgroundKey,sf6Source,...entry})=>entry):[]});},[loaded,scope,projectId,revisionId,areas,preview]);
  const groups=useMemo(()=>overviewLocations(loaded?.scope===scope?loaded.entries:[],devices,context,floorArtwork),[loaded,scope,devices,contextKey]);
  useEffect(()=>{callbacks.current.onChoices?.(groups.map(group=>({id:group.id,label:group.label,disabled:group.overBudget,
    projectReference:group.projectReference,equipmentIds:[...new Set(group.entries.flatMap(entry=>entry.equipmentIds))]})));},[groups]);
  const overviewEntries=useMemo(()=>groups.filter(group=>!group.overBudget).flatMap(group=>group.entries),[groups]);
  function selectFloor(screenId,equipmentId){
    const match=groups.find(group=>!group.overBudget&&group.entries.some(entry=>entry.screenId===screenId));
    if(match&&(!equipmentId||match.scene.elements.some(e=>e.equipmentId===equipmentId)))onChooseFloor?.(match.id,equipmentId);
  }
  const selected=groups.find(group=>group.id===context?.overviewScope);
  if(!host)return renderSpatial?.(overviewEntries,selectFloor)??null;
  if(!selected||selected.overBudget)return createPortal(<p className="empty" role="status">{selected?.overBudget?'此楼层超过总览点位预算，请按模块查看。':message}</p>,host);
  return createPortal(<AuxiliaryLocation floorDisplay={context.spatialOverview?undefined:floorDisplay} key={selected.id} preview={preview} projectId={projectId} revisionId={revisionId} devices={devices} areas={areas} models={models} readings={readings} context={context} overviewGroup={selected} overviewEntries={overviewEntries} onOverviewFloor={selectFloor} directoryControls={directoryControls} onPoints={onPoints} onSelectDevice={onSelectDevice} onClearDevice={onClearDevice} onSessionExpired={onSessionExpired} onLocationChange={onLocationChange}/>,host);
}
