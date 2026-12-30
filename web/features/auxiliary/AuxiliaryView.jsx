import React,{useEffect,useMemo,useRef,useState} from 'react';
import {createPortal} from 'react-dom';
import {mountAuxiliarySurface} from './v2/runtime.mjs';
import {projectAuxiliarySnapshot} from './projection.mjs';
import {auxiliaryAsset} from './native-assets.mjs';
import {SpatialHost} from './spatial/SiteRuntime.jsx';
import {AuxiliaryLocation} from './AuxiliaryLocation.jsx';
import {AuxiliaryOverviewLocation} from './AuxiliaryOverviewLocation.jsx';
import {AuxiliaryAlarmLocation} from './AuxiliaryAlarmLocation.jsx';
import {alarmLocationReference} from '../alarms/location-reference.mjs';
import {currentReminderCandidates} from '../alarms/reminder.mjs';
import {EquipmentMonitoringLinks} from './EquipmentMonitoringLinks.jsx';
import {EquipmentRecords} from './EquipmentRecords.jsx';
import {ControlRuntime} from '../control/ControlRuntime.jsx';
import {LightingSceneControls} from './v2/LightingSceneControls.jsx';
import {createHomeControls} from './v2/home-controls.mjs';
import nativeSurfaceStyles from './v2/live-surface.css?url';
import './auxiliary.css';
import './device-cards/card-styles.css';
import './device-cards/device-visuals.css';
// React owns the data lifecycle. The native business surface owns its DOM,
// layout, appearance dialog, navigation and detail drawer in both entry points.
export function AuxiliaryView(props){
  const root=useRef(null),surface=useRef(null),page=useRef(null),callbacks=useRef(props),[targets,setTargets]=useState({location:null,picker:null});callbacks.current=props;
  const floorDisplay=useState({relief:null});
  const onOpenPlacement=!props.preview&&props.onOpenEngineering&&props.controlContext?.canEditPlacement===true&&props.controlContext.csrfToken&&props.controlContext.actorUserId
    ?reference=>props.onOpenEngineering({...reference,projectId:props.directory.projectId,revisionId:props.revisionId,
      stationId:targets.context.stationId,module:targets.context.module,mode:'map',target:'placement',editPlacement:true,fromMap:true}):undefined;
  const overviewChoices=useRef([]),onOverviewChoices=useRef(choices=>{overviewChoices.current=choices;page.current?.setOverviewLocations(choices);});
  const [alarmTarget,setAlarmTarget]=useState(null),[catalog,setCatalog]=useState(null);
  const alarmBaseline=useRef(null);
  const locationCatalog=useRef(null),onLocationCatalog=useRef(catalog=>{locationCatalog.current=catalog;setCatalog(catalog);page.current?.setLocationCatalog(catalog);});
  const active=props.controlContext?.visible&&!props.preview;
  const patrolAccess=active&&props.controlContext.actorUserId?{actorUserId:props.controlContext.actorUserId,csrfToken:props.controlContext.csrfToken}:null;
  const requested=props.controlContext?.alarmLocation;
  useEffect(()=>{
    if(!active){setAlarmTarget(null);return;}
    if(requested){
      setAlarmTarget(requested);
      props.controlContext.onAlarmLocationConsumed?.(requested);
    }
  },[requested,active]);
  useEffect(()=>{
    const previous=alarmBaseline.current;
    if(!active||!props.alarms){alarmBaseline.current=null;return;}
    const scope=JSON.stringify([props.directory.projectId,props.revisionId,props.controlContext.actorUserId]);
    const baseline=new Map(props.alarms.filter(({state})=>state.synchronized&&!state.indeterminate).map(({rule,state})=>
      [rule.ruleId,{occurrence:state.occurrenceId,source:JSON.stringify([state.identity,state.lastPoint?.sourceGeneration])}]));
    alarmBaseline.current={scope,baseline};
    if(previous?.scope!==scope||requested||alarmTarget||!page.current?.canShowNewAlarm())return;
    const incoming=currentReminderCandidates(props.alarms).filter(({rule,state})=>{
      const last=previous.baseline.get(rule.ruleId);
      return last&&last.source===baseline.get(rule.ruleId)?.source&&last.occurrence!==state.occurrenceId;
    });
    if(incoming.length!==1)return;
    const reference=alarmLocationReference(incoming[0]);
    if(!reference)return;
    const devices=props.directory.equipment.filter(item=>item.pointBindings.some(binding=>binding.pointId===reference.pointId));
    const entries=locationCatalog.current;
    if(devices.length===1&&page.current?.isOnHome(devices[0].stationId)&&entries?.projectId===reference.projectId&&
      entries.revisionId===reference.revisionId&&entries.status==='ready'&&entries.entries.filter(entry=>
        (!entry.stationId||entry.stationId===devices[0].stationId)&&entry.equipmentIds.includes(devices[0].equipmentId)).length===1)setAlarmTarget(reference);
  },[props.alarms,active,props.directory,props.revisionId,props.controlContext?.actorUserId,alarmTarget,requested]);
  const startupStatus=props.preview?'草稿预览 · 待发布':'正在读取辅控监控画面…';
  const snapshot=useMemo(()=>projectAuxiliarySnapshot(props),[props.directory,props.revisionId,props.projectName,props.points,props.readings,props.summaries,props.summaryMode,props.availabilityPending,props.initialAvailability,props.detail,props.alarms,props.alarmMessage,props.canRetryAlarms,props.message,props.canRetryData,props.preview]);
  const options=useRef(null);if(!options.current){const invoke=name=>(...args)=>callbacks.current[name]?.(...args);options.current={asset:auxiliaryAsset,onAppearance:invoke('onAppearance'),onVisiblePoints:invoke('onVisiblePoints'),onDrawerPoints:invoke('onDrawerPoints'),onOpenPoint:invoke('onOpenPoint'),onRefresh:invoke('onRefresh'),onOpenAlarms:invoke('onOpenAlarms'),onOpenOpsView:invoke('onOpenOpsView'),onOpenWorkspaces:invoke('onOpenWorkspaces'),onOpenPassword:invoke('onOpenPassword'),onLogout:invoke('onLogout'),onRendered:(host,context)=>{const next={spatial:host.querySelector('[data-aux-spatial-root]'),context,contextKey:JSON.stringify(context),location:host.querySelector('[data-aux-location-root]'),directoryControls:host.querySelector('[data-aux-location-controls]'),alarmHost:host.querySelector('[data-aux-location-alarms]'),unlocatedHost:host.querySelector('[data-aux-unlocated-root]'),overview:host.querySelector('[data-aux-overview-root]'),picker:host.querySelector('[data-aux-project-picker]'),events:host.querySelector('[data-aux-events-root]'),linkage:host.querySelector('[data-aux-linkage-root]'),control:host.querySelector('[data-aux-control-root]'),lighting:host.querySelector('[data-aux-lighting-root]')};setTargets(previous=>previous.spatial===next.spatial&&previous.location===next.location&&previous.directoryControls===next.directoryControls&&previous.alarmHost===next.alarmHost&&previous.unlocatedHost===next.unlocatedHost&&previous.overview===next.overview&&previous.picker===next.picker&&previous.events===next.events&&previous.linkage===next.linkage&&previous.control===next.control&&previous.lighting===next.lighting&&previous.contextKey===next.contextKey?previous:next);}};}
  useEffect(()=>{
    let disposed=false;const element=root.current,shadow=element.shadowRoot||element.attachShadow({mode:'open'}),styles=document.createElement('link'),host=document.createElement('section'),status=document.createElement('p');
    const homeControls=createHomeControls({
      document:element.ownerDocument,
      getContext:()=>callbacks.current.controlContext&&{...callbacks.current.controlContext,preview:callbacks.current.preview},
      isOnHome:stationId=>page.current?.isOnHome(stationId),
      showStatus:result=>page.current?.setHomeControlStatus(result),
    });
    status.setAttribute('role','status');status.textContent=startupStatus;host.append(status);
    styles.rel='stylesheet';styles.href=nativeSurfaceStyles;host.className='aux-app aux-native';host.dataset.preview=String(props.preview===true);host.setAttribute('aria-label',props.preview?'辅控业务页面草稿预览':'辅控运行监控');surface.current=host;shadow.replaceChildren(styles,host);
    const mount=()=>{if(disposed)return;page.current=mountAuxiliarySurface(host,{...options.current,homeControls,canEditPlacement:callbacks.current.controlContext?.canEditPlacement===true&&!callbacks.current.preview,monitorNavigation:callbacks.current.controlContext?.monitorNavigation,embeddedShell:callbacks.current.embeddedShell===true,hasProjectPicker:!callbacks.current.embeddedShell&&!!callbacks.current.toolbar,linkedMonitoring:true,linkageRuntime:!!callbacks.current.controlContext,snapshot:callbacks.current.snapshot||projectAuxiliarySnapshot(callbacks.current),userName:callbacks.current.userName,onOpenEngineering:callbacks.current.onOpenEngineering?((...args)=>callbacks.current.onOpenEngineering?.(...args)):undefined,onOpenDiagnostics:callbacks.current.onOpenDiagnostics?((...args)=>callbacks.current.onOpenDiagnostics?.(...args)):undefined});page.current.setOverviewLocations(overviewChoices.current);page.current.setLocationCatalog(locationCatalog.current);if(callbacks.current.openReference)page.current.restoreReference(callbacks.current.openReference);};
    styles.addEventListener('load',mount,{once:true});styles.addEventListener('error',()=>{if(!disposed){element.dataset.monitorStyleError='true';status.setAttribute('role','alert');status.textContent='辅控页面样式加载失败，请刷新页面重试。';}},{once:true});
    return()=>{disposed=true;homeControls.destroy();delete element.dataset.monitorStyleError;page.current?.destroy();page.current=null;surface.current=null;shadow.replaceChildren();};
  },[props.directory.projectId,props.revisionId,props.preview,props.controlContext?.canEditPlacement]);
  useEffect(()=>{page.current?.update(snapshot);},[snapshot]);
  options.current.onSessionExpired=props.onSessionExpired;
  options.current.showFloor3D=()=>floorDisplay[1](previous=>({...previous,spatial:true}));
  options.current.onLocateAlarm=record=>{const reference=alarmLocationReference(record);if(reference)setAlarmTarget(reference);};
  const onSiteDevices=useRef((station,ids)=>page.current?.setSiteDevices(station,ids));
  const onLocationPoints=useRef(ids=>page.current?.setLocationPoints(ids));
  const onLocationSelection=useRef(selection=>page.current?.setModuleLocationSelection(selection));
  const onLinkedPoints=useRef(reference=>page.current?.setLinkedPoints(reference));
  const openRelatedDevice=useRef((id,sourcePage)=>page.current?.openRelatedDevice(id,sourcePage)),returnFromRelated=useRef(()=>page.current?.returnFromRelated());
  const drawerModels=useMemo(()=>snapshot.drawerDevices.size?snapshot.devices.map(device=>snapshot.drawerDevices.get(device.id)||device):snapshot.devices,[snapshot]);
  const eventDevice=props.directory.equipment.find(device=>device.equipmentId===targets.context?.drawerEquipmentId);
  const stationCamera=useMemo(()=>({current:null}),[props.directory.projectId,props.revisionId,
    targets.context?.stationId,targets.context?.reload,targets.context?.spatialOverview]);
  function renderSpatial(entries,onFloor){
    return targets.spatial&&!props.preview&&props.controlContext?.visible!==false&&createPortal(
      <SpatialHost key={JSON.stringify([props.directory.projectId,props.revisionId,targets.context.stationId,targets.spatial.dataset.auxSpatialRoot,targets.context.reload])}
        projectId={props.directory.projectId} revisionId={props.revisionId} onSessionExpired={props.onSessionExpired}
        stationCamera={stationCamera} entries={entries} areas={props.directory.areas} onFloor={onFloor}
        catalog={catalog} onPreviewDevice={id=>page.current?.previewStationDevice(id)} onSiteDevices={onSiteDevices.current} onOpenDevice={id=>page.current?.openSiteDevice(id)}
        kind={targets.spatial.dataset.auxSpatialRoot} snapshot={snapshot} context={targets.context}
        alarmHost={targets.alarmHost} onSelectDevice={id=>page.current?.selectLocationDevice(id)}
        onFailure={message=>page.current?.leaveSpatial(message)}/>,targets.spatial);
  }
  return <><section ref={root} className="aux-prototype-host" data-preview={String(props.preview===true)} data-shell-embedded={String(props.embeddedShell===true)} data-map-preview={String(!!targets.location||!!targets.overview)} aria-label={props.preview?'辅控业务页面草稿预览':'辅控运行监控'}><p role="status">{startupStatus}</p></section>
    {<AuxiliaryOverviewLocation renderSpatial={renderSpatial} onChooseFloor={(id,equipmentId)=>page.current?.chooseOverviewFloor(id,equipmentId)} floorDisplay={floorDisplay} preview={props.preview} host={targets.overview} directoryControls={targets.directoryControls} projectId={props.directory.projectId} revisionId={props.revisionId} devices={props.directory.equipment} areas={props.directory.areas} models={snapshot.devices} readings={props.readings} context={targets.context} onChoices={onOverviewChoices.current} onCatalog={onLocationCatalog.current} onPoints={onLocationPoints.current} onSelectDevice={device=>page.current?.selectLocationDevice(device.equipmentId)} onClearDevice={()=>page.current?.selectLocationDevice(null)} onSessionExpired={props.onSessionExpired} onLocationChange={reference=>page.current?.setLocationReference(reference)}/>}
    {targets.location&&createPortal(<AuxiliaryLocation floorDisplay={floorDisplay} preview={props.preview} projectId={props.directory.projectId} revisionId={props.revisionId} devices={props.directory.equipment} areas={props.directory.areas} models={snapshot.devices} readings={props.readings} context={targets.context} directoryControls={targets.directoryControls} alarms={snapshot.alarms} alarmHost={targets.alarmHost} unlocatedHost={targets.unlocatedHost} onOpenPlacement={onOpenPlacement} onLocationSelection={onLocationSelection.current} onAvailability={reference=>page.current?.setLocationAvailability(reference)} onSelectDevice={device=>page.current?.selectLocationDevice(device.equipmentId)} onClearDevice={()=>page.current?.selectLocationDevice(null)} onPoints={onLocationPoints.current} onSessionExpired={props.onSessionExpired} onLocationChange={reference=>page.current?.setLocationReference(reference)}/>,targets.location)}
    {active&&alarmTarget&&createPortal(<AuxiliaryAlarmLocation key={JSON.stringify([alarmTarget.projectId,alarmTarget.revisionId,alarmTarget.ruleId,alarmTarget.occurrenceId])}
      reference={alarmTarget} models={snapshot.devices} records={props.alarms} directory={props.directory} revisionId={props.revisionId}
      catalog={catalog} alarmMessage={props.alarmMessage} onSessionExpired={props.onSessionExpired} onClose={()=>{setAlarmTarget(null);if(alarmTarget.nonce)props.controlContext?.onCloseAlarmLocation?.();}}
      onOpenSpatial={device=>{setAlarmTarget(null);page.current?.openSpatialDevice(device.equipmentId);}}
      onOpenDevice={(device,screenId)=>{setAlarmTarget(null);page.current?.openAlarmDevice(device.equipmentId,screenId);}}/>,document.body)}
    {targets.picker&&props.toolbar&&createPortal(props.toolbar,targets.picker)}
    {targets.lighting&&props.controlContext&&createPortal(<LightingSceneControls context={{...props.controlContext,revisionId:props.revisionId,refreshVersion:props.refreshVersion}} equipmentIds={targets.context.lightingEquipmentIds||[]} preview={props.preview} busy={targets.context.homeControlBusy} onRunBatch={request=>page.current?.runHomeLightingBatch(request)} onOpenScene={reference=>page.current?.openScene(reference)} onConfigure={props.onOpenEngineering?()=>props.onOpenEngineering({projectId:props.directory.projectId,target:'control',controlSection:'lighting'}):undefined}/>,targets.lighting)}
    {targets.linkage&&props.controlContext&&createPortal(<ControlRuntime linkage sceneId={targets.context.sceneReference?.sceneId} sceneEquipmentIds={targets.context.sceneReference?.equipmentIds} context={{...props.controlContext,visible:!!props.controlContext.visible&&!props.preview,preview:props.preview,revisionId:props.revisionId}}/>,targets.linkage)}
    {targets.control&&eventDevice&&props.controlContext&&createPortal(<ControlRuntime key={JSON.stringify([props.directory.projectId,props.revisionId,eventDevice.equipmentId])} equipmentId={eventDevice.equipmentId} intent={targets.context.controlIntent} context={{...props.controlContext,visible:!!props.controlContext.visible&&!props.preview,preview:props.preview,revisionId:props.revisionId}}/>,targets.control)}
    {targets.events&&eventDevice&&createPortal(<React.Fragment key={JSON.stringify([props.directory.projectId,props.revisionId,eventDevice.equipmentId,props.refreshVersion])}>
      <EquipmentMonitoringLinks device={eventDevice} models={drawerModels} stationModules={snapshot.sites[eventDevice.stationId]?.modules} projectId={props.directory.projectId} revisionId={props.revisionId} preview={props.preview} request={targets.context.drawerLinkedRequest} initiallyOpen={targets.context.drawerLinkedOpen} initialPage={targets.context.drawerLinkedPage} returnContext={{sourceId:targets.context.drawerReturnEquipmentId,targetId:eventDevice.equipmentId}} onReturn={returnFromRelated.current} onPoints={onLinkedPoints.current} onOpenDevice={openRelatedDevice.current} alarmReady={snapshot.alarmReady} alarmUncertain={snapshot.alarmUncertain} patrolAccess={patrolAccess} onSessionExpired={props.onSessionExpired}/>
      <EquipmentRecords device={eventDevice} projectId={props.directory.projectId} revisionId={props.revisionId} preview={props.preview} onSessionExpired={props.onSessionExpired}/>
    </React.Fragment>,targets.events)}
  </>;
}
