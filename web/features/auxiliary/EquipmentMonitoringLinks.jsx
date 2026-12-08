import React,{useEffect,useMemo,useRef,useState} from 'react';
import {createMonitoringLinkIndex,monitoringLinkContext,monitoringLinkPage,monitoringLinkPointIds} from './monitoring-links.mjs';
import {EquipmentPatrol} from './EquipmentPatrol.jsx';

export function EquipmentMonitoringLinks({device,models,stationModules,projectId,revisionId,preview=false,request=0,initiallyOpen=false,initialPage=0,onPoints,onOpenDevice,onReturn,returnContext,alarmReady=false,alarmUncertain=false,patrolAccess,onSessionExpired}){
  const index=useMemo(()=>createMonitoringLinkIndex(models),[models]);
  const context=monitoringLinkContext(index,device.equipmentId,{stationId:device.stationId,enabledModules:stationModules});
  const [opened,setOpened]=useState(()=>initiallyOpen?context.key:''),[page,setPage]=useState(initialPage),[changed,setChanged]=useState(false),previousKey=useRef(context.key),panel=useRef(null),callbacks=useRef({onPoints});callbacks.current={onPoints};
  const open=opened===context.key,scope=monitoringLinkPage(context,page),pointIds=monitoringLinkPointIds(context,page,{open,preview}),pointKey=JSON.stringify(pointIds);
  useEffect(()=>{if(previousKey.current!==context.key){previousKey.current=context.key;if(opened)setChanged(true);setOpened('');setPage(0);}},[context.key]);
  useEffect(()=>{setOpened(initiallyOpen?context.key:'');setChanged(false);setPage(initialPage);},[request]);
  useEffect(()=>{const reference={projectId,revisionId,equipmentId:device.equipmentId,request,scopeKey:context.key,page:scope.number,pointIds};callbacks.current.onPoints?.(reference);return()=>callbacks.current.onPoints?.({...reference,pointIds:[]});},[projectId,revisionId,device.equipmentId,pointKey,request]);
  useEffect(()=>{if(initiallyOpen&&open){panel.current?.focus();panel.current?.scrollIntoView({block:'start'});}},[request,open]);
  function toggle(){setOpened(open?'':context.key);setChanged(false);setPage(0);}
  const sourceReturn=returnContext?.targetId===device.equipmentId?index.byId.get(returnContext.sourceId):null;
  const validReturn=sourceReturn&&sourceReturn.stationId===device.stationId&&monitoringLinkContext(index,sourceReturn.id,{stationId:device.stationId,enabledModules:stationModules}).items.some(item=>item.id===device.equipmentId&&item.device);
  const patrolControl=(equipmentId,profile)=>!preview&&patrolAccess&&profile==='patrol'?<EquipmentPatrol key={`${patrolAccess.actorUserId}:${equipmentId}`} projectId={projectId} revisionId={revisionId} equipmentId={equipmentId} access={patrolAccess} onSessionExpired={onSessionExpired}/>:null;
  if(!context.items.length&&!changed&&!sourceReturn&&!['camera','patrol'].includes(device.auxiliaryMonitoring?.profileId))return null;
  return <section ref={panel} tabIndex="-1" className="aux-monitoring-links" aria-label="视频巡视关联监视">
    {sourceReturn&&<p><button type="button" className="button" disabled={!validReturn} aria-label={`返回${sourceReturn.name}的关联监视 · ${sourceReturn.id}`} onClick={()=>onReturn?.(sourceReturn.id)}>返回{sourceReturn.name}的关联监视</button>{!validReturn&&<small>原关联已变化，请从当前目录重新进入。</small>}</p>}
    <div className="aux-linked-heading"><h3>{context.incoming?'引用此视频／巡视设备的业务设备':'关联视频／巡视监视'}</h3><button type="button" className="button" aria-expanded={open} onClick={toggle} disabled={!context.items.length}>{open?'收起关联监视':`展开关联监视（${context.items.length}台）`}</button></div>
    {changed&&<p className="small" role="status">关联目录或角色绑定已变化，旧监视已收起，请重新展开。</p>}
    <p className="small muted">按{preview?'草稿':'已发布'}显式关联，每页4台。{preview?'预览仅核对目录与配置，不读取关联点值。':'显示当前角色值与双时标，告警当时状态需原始记录核对。'}</p>
    {context.source&&patrolControl(device.equipmentId,device.auxiliaryMonitoring?.profileId)}
    {!context.items.length&&<p className="small">当前目录尚无{context.incoming?'业务设备引用':'视频／巡视关联'}。</p>}
    {open&&<><div className="aux-linked-items">{scope.items.map((item,index)=>{
      const model=item.device,m=model?.specialized;
      return <section className="aux-linked-device" key={item.id+':'+index} aria-label={model?`${model.name} · ${item.id}`:item.id}>
        <h4>{model?.name||item.id} <small>{item.id}</small></h4>
        {!model?<p>{item.reason}，请核对工程目录。</p>:<>
          <p className="small"><strong>{m?.label||'专用监视未配置'} · {m?.status||'状态未知'}</strong><br/>{model.room}</p>
          <p className="small">{preview||!alarmReady||alarmUncertain?'关联告警状态待同步':model.activeAlarm?'有活动告警':'未见活动告警状态'}</p>
          <dl className="aux-linked-roles">{(m?.roles||[]).filter(role=>role.configured||role.required).map(role=><div key={role.id}><dt>{role.label}</dt><dd><strong>{role.current?role.value:'未知'} {role.unit}</strong><small>{role.status} · {role.quality}</small><small>源 {role.sourceTime}<br/>接收 {role.receivedTime}</small></dd></div>)}</dl>
          {!!m?.roles.filter(role=>!role.configured&&!role.required).length&&<p className="small muted">未配置选配角色 {m.roles.filter(role=>!role.configured&&!role.required).length} 项。</p>}
          {patrolControl(item.id,m?.profileId)}
          <button type="button" className="button" aria-label={`查看${model.name}详情 · ${item.id}`} onClick={()=>onOpenDevice?.(item.id,scope.number)}>查看{model.name}详情</button>
        </>}
      </section>;
    })}</div><div className="aux-linked-pager"><button type="button" className="button" disabled={!scope.number} onClick={()=>setPage(scope.number-1)}>上一页关联设备</button><span className="small">第 {scope.number+1} / {scope.pages} 页 · 共 {scope.total} 台目录关联</span><button type="button" className="button" disabled={scope.number+1>=scope.pages} onClick={()=>setPage(scope.number+1)}>下一页关联设备</button></div></>}
  </section>;
}
