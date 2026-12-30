import React,{useEffect,useMemo,useRef,useState} from 'react';
import {createPortal} from 'react-dom';
import {ArrowRight,ArrowsOutSimple,CaretLeft,CaretRight,Crosshair,MagnifyingGlass,Minus,Plus,Stack} from '@phosphor-icons/react';
import {auxiliarySections} from '../v2/navigation.mjs';
import {LocationAlarmGroup} from '../LocationAlarms.jsx';
import {spatialSceneForModule} from '../../equipment/auxiliary-spatial.mjs';
import {spatialProjection,stationDisplay} from './live.mjs';
import {spatialEnabled,spatialTabLabel} from './sections.mjs';
import {deviceDrawing} from './device-models.mjs';
import {sceneCaption,sceneGroups} from './scene-placements.mjs';
import {scenes} from './scenes.mjs';
import {controlBuildingFloors} from './floor-stack.mjs';
import {StationFloors} from './StationFloors.jsx';
import {StationSearch} from './StationSearch.jsx';
import './spatial.css';

const nameOf=item=>({transformerWest:'主变区（西）',transformerEast:'主变区（东）'})[item.id]||item.label;

// Labels move with the camera without putting per-frame positions in React state.
function positionLabels(host,points){
  if(!host)return;
  const occupied=[];
  const {clientWidth:width,clientHeight:height}=host;
  const bodies=points.filter(point=>point.rect).map(({rect})=>({
    left:width*rect.left,right:width*rect.right,top:height*rect.top,bottom:height*rect.bottom,
  }));
  const nodes=[...host.children];
  if(!host.hasAttribute('data-room'))nodes.sort((a,b)=>Number(b.ariaPressed==='true')-Number(a.ariaPressed==='true'));
  for(const node of nodes){
    const first=points.find(item=>item.id===node.dataset.instance);
    const peer=node.dataset.peer&&points.find(item=>item.id===node.dataset.peer);
    const point=first&&peer?{x:(first.x+peer.x)/2,y:Math.min(first.y,peer.y)}:first||peer;
    node.hidden=!point;
    if(!point)continue;
    const w=node.offsetWidth,h=node.offsetHeight;
    const x=Math.max(4,Math.min(point.x*width-w/2,width-w-4));
    const preferred=Math.max(4,(point.rect?.top??point.y)*height-h-8);
    const candidates=[preferred,...occupied.flatMap(box=>[box.top-h-4,box.bottom+4])];
    const clear=(top,boxes)=>!boxes.some(box=>x<box.right+4&&x+w+4>box.left&&top<box.bottom+4&&top+h+4>box.top);
    // A front row label can cover an entire instrument behind it. Put that
    // label under its own model before considering more distant free space.
    if(point.rect)candidates.push(point.rect.bottom*height+8);
    const free=candidates.sort((a,b)=>Math.abs(a-preferred)-Math.abs(b-preferred))
      .filter(top=>top>=4&&top+h<=height-4&&clear(top,occupied));
    const y=free.find(top=>clear(top,bodies))??free[0];
    if(y===undefined){node.hidden=true;continue;}
    node.style.transform='translate('+Math.round(x)+'px,'+Math.round(y)+'px)';
    occupied.push({left:x,top:y,right:x+w,bottom:y+h});
  }
}

export function SpatialView({kind,snapshot,context,alarmHost,onSelectDevice,onFailure,preview=false,selectedId,onPick,onSite,onModels,
  catalog,loadDevices=false,
  projectId,revisionId,stationCamera,entries,areas,onFloor,onSessionExpired,buildingDevices,onPreviewDevice,onSiteDevices}){
  const {manifest,url}=scenes[kind];
  const container=useRef(null),labels=useRef(null),viewer=useRef(null),callbacks=useRef(null);
  const [ready,setReady]=useState(false),[loose,setLoose]=useState('');
  const [search,setSearch]=useState(false);
  const overview=kind==='overview';
  const showBuilding=overview&&!!onFloor;
  const floors=useMemo(()=>showBuilding?controlBuildingFloors(entries,areas,context.stationId,projectId):[],
    [showBuilding,entries,areas,context?.stationId,projectId]);
  const expanded=ready&&loose==='controlBuilding'&&floors.length>0;
  const modules=snapshot?.sites[context?.stationId]?.modules||[];
  useEffect(()=>{if(context?.selectedEquipmentId)setLoose('');},[context?.selectedEquipmentId]);
  const projection=spatialProjection(snapshot,context,kind,{automatic:!preview});
  const {items,records,tones,stale}=projection;
  const station=overview&&stationDisplay(projection);
  if(floors.length){
    const id='controlBuilding',environment=station.badges.find(item=>item.instanceId===id);
    station.tones[id]||='';
    station.badges=station.badges.filter(item=>item!==environment);
    station.badges.unshift({instanceId:id,name:'控制楼 · '+floors.length+' 层',tone:environment?.tone,
      status:environment?[environment.name,environment.status].filter(Boolean).join(' · '):'展开楼层'});
  }
  const title=overview?'站区':kind==='water'?'泵房':manifest.label;
  const linked=!overview&&items.find(item=>item.device.id===context?.selectedEquipmentId);
  const groups=loadDevices?sceneGroups(items):[];
  const lastGroup=useRef('');
  const currentGroup=groups.find(group=>group.items.includes(linked))||groups.find(group=>group.key===lastGroup.current)||groups[0];
  const groupIndex=groups.indexOf(currentGroup);
  const visible=currentGroup?.items||items;
  const dynamic=!!visible[0]?.model;
  const placements=dynamic?visible.map(({instanceId,model})=>({instanceId,model})):null;
  const drawing=linked&&catalog?.status==='ready'&&deviceDrawing(catalog.entries,context.stationId,linked.device.id);
  useEffect(()=>{if(currentGroup)lastGroup.current=currentGroup.key;},[currentGroup?.key]);
  function changeGroup(index){
    const target=groups[index]?.items[0];
    if(target)onSelectDevice(target.device.id);
  }
  const byInstance=id=>items.find(item=>item.instanceId===id);
  const canLink=id=>spatialSceneForModule(kind)?.instances.some(item=>item.id===id);
  const selected=preview?selectedId:overview?loose:context.selectedEquipmentId?linked?.instanceId||'':loose;
  const instance=manifest.instances.find(item=>item.id===selected);
  const shortcuts=overview&&!preview&&instance?auxiliarySections.filter(section=>!section.deferred
    &&instance.shortcuts?.includes(section.id)&&spatialEnabled(section.id,modules)):[];
  const display=overview?station.tones:currentGroup?Object.fromEntries(visible.map(i=>[i.instanceId,i.tone])):tones;
  const count=items.length?'已关联 '+items.length+' 台':'当前范围无已关联设备';
  function pick(id){
    if(preview){onPick(id);return;}
    if(overview){setSearch(false);setLoose(id);return;}
    const item=byInstance(id);
    setLoose(item?'':id);
    onSelectDevice(item?.device.id||null);
  }
  callbacks.current={pick,onFailure};
  useEffect(()=>{
    const abort=new AbortController();
    const {signal}=abort;
    const fail=message=>{
      if(signal.aborted)return;
      abort.abort();
      callbacks.current.onFailure(message);
    };
    const timeout=setTimeout(()=>fail('三维资源加载超时，已返回常规视图。'),20000);
    async function open(){
      const catalog=spatialSceneForModule(kind);
      if(!overview&&(!catalog||catalog.id!==manifest.id||catalog.version!==manifest.version||catalog.sha256!==manifest.sha256)){
        fail('三维模型版本不一致，已返回常规视图。');return;
      }
      const {mountSpatial}=await import('./viewport.mjs');
      if(signal.aborted)return;
      const scene=await mountSpatial(container.current,{manifest,url,signal,stationCamera:overview?stationCamera:null,
        deviceScene:loadDevices?kind:null,
        onProject:points=>positionLabels(labels.current,points),onSelect:id=>callbacks.current.pick(id),fail});
      if(!signal.aborted&&scene){viewer.current=scene;setReady(true);}
    }
    open().catch(()=>fail('三维场景加载失败，已返回常规视图。')).finally(()=>clearTimeout(timeout));
    return ()=>{clearTimeout(timeout);abort.abort();viewer.current=null;};
  },[manifest,url,kind,overview,stationCamera,loadDevices]);
  const badges=overview?station.badges:visible.map(item=>({...item,name:dynamic?sceneCaption(item.device):item.device.name}));
  const signature=JSON.stringify(badges.map(({instanceId,tone,name,status,model})=>[instanceId,tone,name,status,model]));
  useEffect(()=>{if(ready)viewer.current.setDisplay(selected,display,placements);},[ready,selected,signature]);
  useEffect(()=>{
    if(ready&&linked&&!overview)viewer.current.reveal(linked.instanceId);
  },[ready,context?.focus,linked?.instanceId,overview]);
  const tools=[
    [Minus,'缩小',()=>viewer.current.zoom(1.25)],
    [Plus,'放大',()=>viewer.current.zoom(.8)],
    [Crosshair,'聚焦所选对象',()=>viewer.current.fit(selected),!selected],
    [ArrowsOutSimple,'恢复全景',()=>viewer.current.fit('')],
  ];
  return <section className={'aux-spatial'+(preview?' is-preview':'')} aria-label={manifest.label+'三维示意'}
    onKeyDown={event=>{
      if(event.key==='Escape'&&(search||expanded)){event.stopPropagation();if(search)setSearch(false);else pick('');}
    }}>
    <header>
      {overview&&!preview?
        <select className="spatial-kind" aria-label="站区设施" disabled={!ready} value={selected}
          onChange={event=>pick(event.target.value)}>
          <option value="">站区示意</option>
          {manifest.instances.map(item=><option value={item.id} key={item.id}>
            {expanded&&item.id==='controlBuilding'?'控制楼 · 分层示意':nameOf(item)}
          </option>)}
        </select>:
        <span className="spatial-kind">{dynamic?spatialTabLabel(kind):title+'示意'}{!preview&&' · '+count}</span>}
      {currentGroup&&<div className="scene-group">
        {groups.length>1&&<button className="button" type="button" aria-label="上一组" disabled={!ready||!groupIndex}
          onClick={()=>changeGroup(groupIndex-1)}><CaretLeft/></button>}
        <select className="filter-select" aria-label="区域或设备分组" value={groupIndex} disabled={!ready}
          onChange={event=>changeGroup(Number(event.target.value))}>
          {groups.map((group,i)=><option key={group.key} value={i}>{group.label} · {group.items.length} 台</option>)}
        </select>
        {groups.length>1&&<button className="button" type="button" aria-label="下一组" disabled={!ready||groupIndex===groups.length-1}
          onClick={()=>changeGroup(groupIndex+1)}><CaretRight/></button>}
      </div>}
      {expanded?<button type="button" className="button site-link" onClick={()=>pick('')}><Stack size={16}/>收起楼层</button>:
        onSite&&<button type="button" className="button site-link" onClick={onSite}>现场模型</button>}
      {buildingDevices&&<button className="button site-link" type="button" aria-expanded={search} disabled={!ready}
        onClick={()=>setSearch(!search)}><MagnifyingGlass size={16}/>查找设备</button>}
      {onModels&&<button type="button" className="link-button" onClick={onModels}>外形预览</button>}
      {shortcuts.map(section=>
        <button type="button" className="link-button" data-spatial-open={section.id} key={section.id}>
          {spatialTabLabel(section.id)}<ArrowRight size={14} aria-hidden="true"/>
        </button>)}
      {stale>0&&<span className="spatial-stale">{stale} 台关联待复核</span>}
      <div className="spatial-tools">
        {tools.map(([Icon,label,action,disabled])=><button key={label} type="button" className="button" title={label}
          aria-label={label} disabled={!ready||disabled} onClick={action}><Icon size={17}/></button>)}
      </div>
    </header>
    <div className="spatial-stage">
      <div className="spatial-canvas" ref={container}/>
      {!ready&&<span role="status">正在加载三维场景…</span>}
      {expanded?<StationFloors key={JSON.stringify(floors)} viewer={viewer.current} positionLabels={positionLabels}
        {...{floors,entries,areas,projectId,revisionId,context,snapshot,onFloor,onSessionExpired,buildingDevices,onSiteDevices}}/>:
      ready&&<div className="spatial-labels" data-room={dynamic||undefined} ref={labels}>
        {badges.map(({instanceId:id,peer,tone,name,status,device,model})=><button key={id} type="button" className="spatial-badge"
          data-tone={tone} data-instance={id} data-model={model} data-equipment-id={device?.id}
          data-peer={peer} aria-pressed={id===selected||!!peer&&peer===selected}
          title={[device?.name||name,status].filter(Boolean).join(' · ')} onClick={()=>pick(id)}>
          <strong>{name}</strong>{status&&<span>{status}</span>}
        </button>)}
      </div>}
      {search&&buildingDevices&&<StationSearch devices={buildingDevices} floors={floors} entries={entries}
        onClose={()=>setSearch(false)} onFloor={onFloor} onPreviewDevice={onPreviewDevice}/>}
    </div>
    {!preview&&!overview&&<footer>
      {loadDevices?<select aria-label="定位场景设备" className="filter-select" disabled={!ready} value={linked?.instanceId||''}
        onChange={event=>pick(event.target.value)}>
        <option value="">选择设备</option>
        {groups.map(group=><optgroup key={group.key} label={group.label}>{group.items.map(item=>
          <option key={item.instanceId} value={item.instanceId}>{item.device.name}</option>)}</optgroup>)}
      </select>:<select aria-label={title+'设备示意'} className="filter-select" disabled={!ready} value={selected}
        onChange={event=>pick(event.target.value)}>
        <option value="">选择示意设备</option>
        {manifest.instances.map(item=><option value={item.id} key={item.id}>{nameOf(item)} · {byInstance(item.id)?.device.name||(canLink(item.id)?'无可见关联':'仅作示意')}</option>)}
      </select>}
      {drawing&&<button type="button" className="link-button" data-locate-floor={linked.device.id}>定位到 {drawing.name}</button>}
      {dynamic&&<span className="muted">{linked&&!drawing&&catalog?.status==='ready'?'现场未定位 · ':''}示意布局</span>}
      {linked&&<span className="spatial-value" title={linked.device.name}>{linked.status} · 源时标 {linked.device.sourceTime}</span>}
      {!linked&&(instance||context.selectedEquipmentId)&&<span className="muted">{instance&&!canLink(instance.id)?'该对象仅作示意':'当前范围无对应关联'}</span>}
      <button type="button" className="button" data-spatial-open="overview">返回三维站区</button>
    </footer>}
    {!overview&&alarmHost&&records.length>0&&createPortal(<LocationAlarmGroup title={title+'关联告警'} records={records}
      models={new Map(items.map(item=>[item.device.id,item.device]))} selectedId={context.selectedEquipmentId}
      onSelect={id=>{setLoose('');onSelectDevice(id);}} expanded/>,alarmHost)}
  </section>;
}
