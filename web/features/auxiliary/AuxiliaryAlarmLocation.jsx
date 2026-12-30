import {sceneModel} from './spatial/scene-placements.mjs';
import {spatialCurrent} from '../equipment/auxiliary-spatial.mjs';
import React,{useEffect,useMemo,useState} from 'react';
import {Dialog} from '../../shared/ui/engineering-ui.jsx';
import {createAuxiliaryLocationClient} from '../screens/client.mjs';
import {SceneSvg} from '../screens/SceneSvg.jsx';
import {isPdfOutlineBackground} from '../screens/cad-background.mjs';
import {conditionNames} from '../alarms/model.mjs';
import {alarmLocationReference} from '../alarms/location-reference.mjs';
import {enabledModulesFor,moduleFor} from './model.mjs';
import {locationMarkers} from './location-presentation.mjs';
import './alarm-location.css';

const AlarmDrawing=React.memo(SceneSvg);

function AlarmFloor({entry,device,projectId,revisionId,onSessionExpired,onDetails}) {
  const [result,setResult]=useState(null);
  useEffect(()=>{
    let stopped=false,timer;
    const lifetime=new AbortController();
    const client=createAuxiliaryLocationClient({projectId,revisionId});
    async function read() {
      const signal=AbortSignal.any([lifetime.signal,AbortSignal.timeout(10000)]);
      try {
        const body=await client.get(entry.screenId,true,signal);
        if(body.revisionId!==revisionId||body.rowVersion!==entry.rowVersion||body.scene.screenId!==entry.screenId)
          throw Error('已发布图纸版本已变化，请刷新监控后重新定位。');
        const markers=locationMarkers(body.scene,[device]);
        if(!markers.length) throw Error('该设备在当前发布图中没有位置。');
        // Show static drawing geometry and the chosen device only. Other equipment
        // references and point-bound graphics have their own runtime read scope.
        const scene={...body.scene,elements:body.scene.elements.filter(element=>!element.equipmentId&&!element.binding&&
          !Object.keys(element.statusBindings||{}).length&&!(body.scene.navigation&&element.groupId===body.scene.navigation.groupId))};
        if(!stopped)setResult({scene,markers});
      } catch(error) {
        if(stopped)return;
        setResult({error:error.message||'当前无法读取已发布位置图。'});
        if(error.status===401)onSessionExpired?.();
      } finally {if(!stopped)timer=setTimeout(read,15000);}
    }
    void read();
    return ()=>{stopped=true;lifetime.abort();clearTimeout(timer);};
  },[entry.screenId,entry.rowVersion,device.equipmentId,projectId,revisionId,onSessionExpired]);
  if(!result?.scene)return <p role="status">{result?.error||'正在读取已发布位置图…'}</p>;
  const {scene,markers}=result,unconfirmed=markers.some(marker=>marker.placementStatus==='provisional');
  return <>
    <p role="status">{scene.name} · {device.name}{unconfirmed?' · 含临时位置，待工程确认':''}</p>
    <div className="aux-alarm-floor" style={{aspectRatio:`${scene.width}/${scene.height}`,width:`min(100%, ${60*scene.width/scene.height}vh)`}}>
      <AlarmDrawing scene={scene} cadOutlineOnly={isPdfOutlineBackground(scene.cadBackground)}/>
      {markers.map(marker=><button type="button" key={marker.key} className="aux-alarm-pin"
        style={{left:(100*marker.x/scene.width)+'%',top:(100*marker.y/scene.height)+'%'}}
        title={device.name} aria-label={'查看设备详情 · '+device.name} onClick={onDetails}>◎</button>)}
    </div>
  </>;
}

export function AuxiliaryAlarmLocation({models,reference,records,directory,revisionId,catalog,alarmMessage,onSessionExpired,onClose,onOpenDevice,onOpenSpatial}){
  const [chosenDevice,chooseDevice]=useState(''),[chosenScreen,chooseScreen]=useState('');
  const matches=reference.projectId===directory.projectId && reference.revisionId===revisionId;
  const record=matches&&records?.find(item=>{
    if(item.rule.ruleId!==reference.ruleId) return false;
    const latest=alarmLocationReference(item);
    return latest?.occurrenceId===reference.occurrenceId && latest.pointId===reference.pointId;
  });
  const devices=useMemo(()=>{
    if(!record)return [];
    const modules=enabledModulesFor(directory);
    return directory.equipment.filter(device=>modules.includes(moduleFor(device))&&
      device.pointBindings.some(binding=>binding.pointId===reference.pointId));
  },[record,directory,reference.pointId]);
  const device=chosenDevice?devices.find(item=>item.equipmentId===chosenDevice):devices.length===1?devices[0]:null;
  const catalogMatches=catalog?.projectId===reference.projectId&&catalog?.revisionId===revisionId;
  const entries=device&&catalogMatches?catalog.entries.filter(entry=>(!entry.stationId||entry.stationId===device.stationId)&&
    entry.equipmentIds.includes(device.equipmentId)):[];
  const drawing=chosenScreen?entries.find(entry=>entry.screenId===chosenScreen):entries.length===1?entries[0]:null;
  const openDetails=()=>{if(device&&record)onOpenDevice(device,drawing?.screenId);};
  return <Dialog title="告警地点" wide className="aux-alarm-location" onClose={onClose} footer={<>
    {device&&onOpenSpatial&&(spatialCurrent(device)||models?.some(d=>d.id===device.equipmentId&&sceneModel(d)))&&<button type="button" className="eg-button"
      onClick={()=>onOpenSpatial(device)}>三维定位</button>}
    {device&&<button type="button" className="eg-button eg-button-primary" onClick={openDetails}>查看设备详情</button>}
    <button type="button" className="eg-button" onClick={onClose}>关闭</button></>}>
    {!record?<p role="status">{!matches?'告警所属工程或已发布修订已变化。':records==null?(alarmMessage||'正在核对当前告警读取权限和状态…'):'当前无法核实该次告警，请返回告警中心查看最新状态。'}</p>:<>
      <p>{conditionNames[record.rule.kind]||record.rule.ruleId} · {record.state.active?'发生中':'已恢复'} · {record.state.acknowledged?'已确认':'未确认'}</p>
      {record.rule.kind==='crossPoint'&&<p>本次组合判定的触发点 · {reference.pointId}</p>}
      {!devices.length?<p role="status">当前可见设备没有绑定该告警点。</p>:(devices.length>1||!device)&&<label>关联设备
        <select value={device?.equipmentId||''} onChange={event=>{chooseDevice(event.target.value);chooseScreen('');}}>
          <option value="">请选择设备</option>{devices.map(item=><option key={item.equipmentId} value={item.equipmentId}>{item.name} · {item.code||item.equipmentId}</option>)}
        </select></label>}
      {device&&(!catalogMatches||catalog.status==='loading'?<p role="status">正在读取已发布楼层…</p>:
        catalog.status==='error'?<p role="alert">无法读取已发布位置图目录，请刷新监控后重试。</p>:
        !entries.length?<p role="status">{device.name} 尚未在当前可读的已发布图纸上定位。</p>:
        <>{(entries.length>1||!drawing)&&<label>已发布位置图
          <select value={drawing?.screenId||''} onChange={event=>chooseScreen(event.target.value)}>
            <option value="">请选择图纸</option>{entries.map(item=><option key={item.screenId} value={item.screenId}>{item.name}</option>)}
          </select></label>}
          {drawing&&<AlarmFloor key={JSON.stringify([reference.projectId,revisionId,device.equipmentId,drawing.screenId,drawing.rowVersion])}
            entry={drawing} device={device} projectId={reference.projectId} revisionId={revisionId}
            onSessionExpired={onSessionExpired} onDetails={openDetails}/>}</>)}
    </>}
  </Dialog>;
}
