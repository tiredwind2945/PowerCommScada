import {outputDisplayState} from './runtime-model.mjs';
import React,{useEffect,useRef,useState} from 'react';
import {createDataClient} from '../data/client.mjs';
import {readContinuousDirectory} from '../data/continuous.mjs';
import {createPublishedConfigurationClient} from '../project/published-client.mjs';
import {Icon} from '../screens/ScreenUI.jsx';
const stateNames={running:'运行中',connecting:'连接中',initializing:'初始化中',starting:'启动中',disconnected:'连接中断',error:'异常',stopped:'已停止',stopping:'停止中',unavailable:'无法观测'};
export function RuntimeTroubleshooting({target,config,result,fresh,onClose,onPoints,onConfigure,onSessionExpired}) {
  const [data,setData]=useState({busy:true}),frame=useRef(null);
  const matches=target.revisionId===result.revisionId;
  const node=result.nodes.find(n=>n.nodeId===target.nodeId),row=node?.observation.runtimeStatistics.find(r=>r.channelId===target.channelId);
  const destination=config.configuration.destinations.find(d=>d.destinationId===target.destinationId);
  const mapped=new Set(config.configuration.mappings.filter(m=>m.destinationId===target.destinationId).map(m=>m.sourcePointId));
  useEffect(()=>{
    const prior=document.activeElement;frame.current?.querySelector('button')?.focus();
    const key=e=>{if(e.key==='Escape'){e.preventDefault();onClose();}if(e.key==='Tab'){const controls=[...frame.current.querySelectorAll('button:not(:disabled),a[href],input,select,summary,[tabindex="0"]')];if(!controls.length)return;const first=controls[0],last=controls.at(-1);if(e.shiftKey&&document.activeElement===first){e.preventDefault();last.focus();}else if(!e.shiftKey&&document.activeElement===last){e.preventDefault();first.focus();}}};
    const panel=frame.current;panel?.addEventListener('keydown',key);return()=>{panel?.removeEventListener('keydown',key);if(prior?.isConnected)prior.focus();};
  },[]);
  useEffect(()=>{
    let active=true;const abort=new AbortController();setData({busy:true});
    if(!matches){setData({error:'发布版本已变化，请关闭后重新选择通道。'});return()=>abort.abort();}
    (async()=>{
      const catalog=await readContinuousDirectory(createDataClient({projectId:target.projectId,purpose:'realtime'}),{projectId:target.projectId,expectedActiveRevisionId:target.revisionId},abort.signal);
      let published=null,addressError='';
      if(!target.destinationId)try{published=await createPublishedConfigurationClient(target).read(abort.signal);}catch(error){if(error.status===401)throw error;addressError=error.status===403?'当前账号无权读取采集连接配置。':error.message;}
      if(active)setData({catalog,published,addressError});
    })().catch(error=>{if(active){setData({error:error.message});if(error.status===401)onSessionExpired?.();}});
    return()=>{active=false;abort.abort();};
  },[target.projectId,target.revisionId,target.channelId,matches]);
  const channel=data.published?.channels.find(c=>c.id===target.channelId&&c.nodeId===target.nodeId);
  const points=data.catalog?.points.filter(p=>target.destinationId?mapped.has(p.pointId):p.sources.some(s=>s.nodeId===target.nodeId&&s.channelId===target.channelId))||[];
  const settings=destination?.[destination.protocol]||channel?.settings;
  const recentTime=target.destinationId?(row?.udp?.lastSendTime||row?.lastSubmitTime):row?.lastReceiveTime;
  const name=target.name||destination?.name||'采集通道';
  const showPoints=()=>onPoints({...target,name,pointIds:points.map(p=>p.pointId)});
  return <aside ref={frame} className="pc-runtime-drawer" role="dialog" aria-modal="true" aria-label="通道排障详情">
    <header><div><span>运行排障 · {target.destinationId?'转发目标':'采集通道'}</span><h2>{name}</h2></div><button type="button" aria-label="关闭排障详情" onClick={onClose}><Icon name="close"/></button></header>
    <section><h3>当前观测</h3><dl><dt>运行状态</dt><dd>{matches&&fresh?(target.destinationId&&outputDisplayState(row)==='outputBlocked'?'输出受阻':stateNames[row?.state])||'未取得观测':'待核验'}</dd><dt>最近{target.destinationId?'发送 / 提交':'接收'}</dt><dd>{recentTime?new Date(recentTime).toLocaleString('zh-CN',{timeZone:'Asia/Shanghai',hour12:false}):'暂无记录'}</dd>{target.destinationId&&<><dt>累计{row?.udp?'拒绝':'失败'}</dt><dd>{row?.udp?.rejectedRequests??row?.failedRequests??'未取得观测'}</dd></>}</dl><p>{fresh?'状态来自最近一次有效观测。':'观测无效或过期，不能据旧状态判断当前连接。'}服务端暂未提供具体错误原因；拒绝计数为本次运行累计值。{row?.udp&&' UDP 发送成功不代表接收端收到。'}</p></section>
    <section><h3>已发布连接配置</h3>{data.busy?<p role="status">读取配置和关联点位…</p>:data.error?<p role="alert">{data.error}</p>:data.addressError?<p role="alert">{data.addressError}</p>:settings?<dl><dt>地址</dt><dd>{settings.remoteAddress||settings.listenAddress}:{settings.remotePort??settings.port}</dd><dt>协议</dt><dd>{destination?.protocol||channel?.protocol}</dd>{settings.commonAddress!==undefined&&<><dt>公共地址</dt><dd>{settings.commonAddress}</dd></>}{settings.stationId!==undefined&&<><dt>站号</dt><dd>{settings.stationId}</dd></>}</dl>:<p>当前版本未找到此连接配置，不能自动匹配其他通道。</p>}</section>
    <section><div className="pc-runtime-drawer-heading"><h3>关联点位</h3><span>{data.catalog?`${points.length} 个授权点位`:'未完成读取'}</span></div><p>{points.slice(0,5).map(p=>p.name).join('、')}{points.length>5?'…':''}</p><button type="button" disabled={!matches||!data.catalog} onClick={()=>{showPoints();onClose();}}>查看相关点位</button></section>
    {data.navigationError&&<p role="alert">{data.navigationError}</p>}
    {onConfigure&&<button className="pc-runtime-configure" type="button" disabled={!matches||!data.catalog} onClick={async()=>{try{await onConfigure({...target,name});}catch(error){setData(previous=>({...previous,navigationError:error.message}));}}}>定位到对应配置</button>}
    <details><summary>节点与版本</summary><dl><dt>节点</dt><dd>{target.nodeId}</dd><dt>通道</dt><dd>{target.channelId}</dd><dt>已发布版本</dt><dd>{target.revisionId}</dd></dl></details>
  </aside>;
}
