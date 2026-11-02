import {RuntimeChannelList} from './RuntimeChannelList.jsx';
import {createPublishedConfigurationClient} from '../project/published-client.mjs';
import {RuntimeTroubleshooting} from './RuntimeTroubleshooting.jsx';
import {Icon} from '../screens/ScreenUI.jsx';
import {channelDisplayName} from '../data/directory-labels.mjs';
import React, {useEffect, useId, useState} from 'react';
import {createForwardingClient} from './client.mjs';
import {createScadaRequester} from '../../shared/http/scada-http.mjs';
import {validateRuntime, outputDisplayState} from './runtime-model.mjs';
import './runtime-status.css';
const states = {outputBlocked:'输出受阻',running:'运行中',connecting:'连接中',initializing:'初始化中',starting:'启动中',disconnected:'连接中断',error:'异常',stopped:'已停止',stopping:'停止中',unavailable:'无法观测'};
const displayTime = time => time ? new Date(time).toLocaleTimeString('zh-CN',{timeZone:'Asia/Shanghai',hour12:false}) : '暂无';
const fullTime = time => time ? new Date(time).toLocaleString('zh-CN',{timeZone:'Asia/Shanghai',hour12:false}) + ' UTC+8' : '尚无记录';
const count = value => {try {return BigInt(value).toLocaleString('en-US');} catch {return '—';}};
function Status({fresh, state, disabled = false}) {
  const tone = disabled ? 'neutral' : !fresh ? 'waiting' : state === 'running' ? 'good' : ['error','disconnected','outputBlocked'].includes(state) ? 'bad' : 'waiting';
  return <span className="pc-runtime-badge" data-tone={tone}>{disabled ? '配置停用' : !fresh ? '待核验' : states[state] || '状态未知'}</span>;
}
function Metric({label, value, unit, warning = false}) {
  return <div className="pc-runtime-metric" data-warning={warning}><span>{label}<small> · {unit}</small></span><div><strong>{count(value)}</strong></div></div>;
}
export function RuntimeStatus({projectId, channels = [], visible, onSessionExpired, onPoints, onConfigure, openReference, selectedTarget}) {
  const [collapsed,setCollapsed]=useState(false);
  const overviewId=useId();
  const [publishedInputs,setPublishedInputs]=useState(null);
  const [selected,setSelected]=useState(openReference?.projectId===projectId?openReference:null);
  const [state,setState]=useState({loading:true}),[clock,setClock]=useState(0);
  useEffect(()=>{setSelected(openReference?.projectId===projectId?openReference:null);},[projectId,openReference?.nonce]);
  useEffect(()=>{
    if(!projectId||!visible)return;
    let current=true,timer;const abort=new AbortController();
    setState({loading:true});
    const poll=async()=>{
      const started=performance.now();
      try {
        const config=await createForwardingClient({projectId}).published(abort.signal);
        const request=createScadaRequester();
        const result=validateRuntime(await request(`/api/v1/forwarding/runtime?${new URLSearchParams({projectId})}`,{signal:abort.signal}),projectId,config.revisionId);
        if(current)setState({config,result,started});
      } catch(error) {
        if(current) {setState({error:error.status===404?'尚无已发布配置。':error.message||'运行状态暂不可用。'});if(error.status===401)onSessionExpired?.();}
      } finally {if(current)timer=setTimeout(poll,3000);}
    };
    void poll();const expiry=setInterval(()=>setClock(performance.now()),1000);
    return ()=>{current=false;abort.abort();clearTimeout(timer);clearInterval(expiry);};
  },[projectId,visible]);
  const revisionId=state.result?.revisionId;
  useEffect(()=>{
    setPublishedInputs(null);
    if(!visible||!projectId||!revisionId)return;
    let current=true,timer;const abort=new AbortController();
    const read=async()=>{
      try{const body=await createPublishedConfigurationClient({projectId,revisionId}).read(abort.signal);if(current)setPublishedInputs({projectId,revisionId,channels:body.channels});}
      catch(error){if(current){setPublishedInputs({projectId,revisionId,error:error.status===403?'无权读取采集地址':error.message||'采集地址暂不可用'});if(error.status===401)onSessionExpired?.();}}
      finally{if(current)timer=setTimeout(read,30000);}
    };
    void read();return()=>{current=false;abort.abort();clearTimeout(timer);};
  },[projectId,revisionId,visible]);
  const inputConfiguration=publishedInputs?.projectId===projectId&&publishedInputs?.revisionId===revisionId?publishedInputs:null;
  if(!visible||!projectId)return null;
  const destinations=state.config?.configuration.destinations||[];
  const multi=(state.result?.nodes.reduce((n,node)=>n+node.outputs.length,0)||0)>1||(state.result?.nodes.reduce((n,node)=>n+node.observation.runtimeStatistics.filter(r=>!node.outputs.some(o=>o.channelId===r.channelId)).length,0)||0)>1;
  return <section className="pc-forward-runtime" aria-label="采集与转发运行状态">
    <div className="pc-runtime-section-heading"><h2><button type="button" className="pc-runtime-toggle" aria-expanded={!collapsed} aria-controls={overviewId} onClick={()=>{setCollapsed(v=>!v);setSelected(null);}}><Icon name="chevron" size={14}/><span>通信概览</span><small>{collapsed?'展开':'收起'}</small></button></h2><span>基于已发布配置 · 每 3 秒刷新</span></div>
    <div id={overviewId} hidden={collapsed}>
    {state.loading && <div className="pc-runtime-placeholder" role="status"><Icon name="refresh"/>正在读取节点运行状态…</div>}
    {state.error && <div className="pc-runtime-placeholder" data-tone="bad" role="alert"><Icon name="warning"/>{state.error}</div>}
    {state.result?.nodes.map(node => {
      const o=node.observation, fresh=o.status==='current'&&Math.max(clock,performance.now())-state.started<o.validForMillis;
      const outputs=new Map(node.outputs.map(v=>[v.channelId,v.destinationId]));
      const inputs=o.runtimeStatistics.filter(row=>!outputs.has(row.channelId));
      return <div className="pc-runtime-node" key={node.nodeId}>
        {!fresh && <p className="pc-runtime-stale" role="status"><Icon name="warning" size={16}/>{o.status==='unknown'?'节点状态未知，正在等待有效观测。':'观测已过期，请检查节点连接。以下为上次观测。'}</p>}
        <div className={`pc-forward-runtime-grid${multi?' pc-runtime-multi':''}`}>
          <article className="pc-runtime-card pc-runtime-input">
            <header><span className="pc-runtime-icon"><Icon name="binding" size={20}/></span><h3>采集输入</h3><span className="pc-runtime-direction">现场装置</span></header>
            {multi ? <RuntimeChannelList selectedTarget={selectedTarget} onSelect={onPoints} onDetails={setSelected} rows={inputs.map((row,index)=>{
              const name=channelDisplayName(channels.find(c=>c.nodeId===node.nodeId&&c.channelId===row.channelId)||{},index,inputs.length);
              const settings=inputConfiguration?.channels?.find(c=>c.id===row.channelId&&c.nodeId===node.nodeId)?.settings;
              return {target:{projectId,revisionId,nodeId:node.nodeId,channelId:row.channelId,name},address:settings?.remoteAddress?`${settings.remoteAddress}:${settings.port}`:inputConfiguration?.error||'采集地址待核验',status:<Status fresh={fresh} state={row.state}/>,countLabel:'累计接收 · 点值',count:count(row.receivedPoints),timeLabel:'最近接收',time:displayTime(row.lastReceiveTime),fullTime:fullTime(row.lastReceiveTime)};
            })}/> : inputs.length ? inputs.map((row,index) => <div className="pc-runtime-channel" key={row.channelId}>
              <div className="pc-runtime-channel-heading"><button className="pc-runtime-open" type="button" title="查看采集通道排障详情" onClick={()=>setSelected({projectId,revisionId:state.result.revisionId,nodeId:node.nodeId,channelId:row.channelId,name:channelDisplayName(channels.find(c=>c.nodeId===node.nodeId&&c.channelId===row.channelId)||{},index,inputs.length)})}>{channelDisplayName(channels.find(c=>c.nodeId===node.nodeId&&c.channelId===row.channelId)||{},index,inputs.length)}<small title={inputConfiguration?.error}>{(()=>{const settings=inputConfiguration?.channels?.find(c=>c.id===row.channelId&&c.nodeId===node.nodeId)?.settings;return settings?.remoteAddress?`${settings.remoteAddress}:${settings.port}`:inputConfiguration?.error||(!inputConfiguration?'读取采集地址…':'采集地址未提供');})()}</small><Icon name="chevron" size={12}/></button><Status fresh={fresh} state={row.state}/></div>
              <div className="pc-runtime-metrics"><Metric label="累计接收" value={row.receivedPoints} unit="点值"/><div className="pc-runtime-time"><span>最近接收</span><time title={fullTime(row.lastReceiveTime)}>{displayTime(row.lastReceiveTime)}</time></div></div>
            </div>) : <p className="pc-runtime-empty">暂无有效采集观测</p>}
          </article>
          <article className="pc-runtime-card pc-runtime-output">
            <header><span className="pc-runtime-icon"><Icon name="upload" size={20}/></span><h3>转发输出</h3><span className="pc-runtime-direction">接收端装置</span></header>
            {multi ? <RuntimeChannelList selectedTarget={selectedTarget} onSelect={onPoints} onDetails={setSelected} rows={node.outputs.map(output=>{
              const d=destinations.find(v=>v.destinationId===output.destinationId),row=o.runtimeStatistics.find(v=>v.channelId===output.channelId),p=d?.[d.protocol],time=row?.udp?.lastSendTime??row?.lastSubmitTime;
              return {target:{projectId,revisionId,nodeId:node.nodeId,channelId:output.channelId,destinationId:output.destinationId,name:d?.name||'转发目标',pointIds:state.config.configuration.mappings.filter(m=>m.destinationId===output.destinationId).map(m=>m.sourcePointId)},address:p?`${p.remoteAddress||p.listenAddress}:${p.remotePort||p.port}`:'地址待核验',status:<Status fresh={fresh&&!!row} state={outputDisplayState(row)} disabled={d?.enabled===false}/>,countLabel:row?.udp?'本机已发送 · 数据报':`已提交请求 · 次（累计失败 ${count(row?.failedRequests)}）`,count:count(row?.udp?.sentDatagrams??row?.submittedRequests),timeLabel:row?.udp?'最近发送':'最近提交',time:displayTime(time),fullTime:fullTime(time)};
            })}/> : node.outputs.map(output => {
              const d=destinations.find(v=>v.destinationId===output.destinationId),row=o.runtimeStatistics.find(v=>v.channelId===output.channelId),p=d?.[d.protocol];
              return <div className="pc-runtime-channel" key={output.destinationId}>
                <div className="pc-runtime-channel-heading"><button className="pc-runtime-open" type="button" title="查看转发目标排障详情" onClick={()=>setSelected({projectId,revisionId:state.result.revisionId,nodeId:node.nodeId,channelId:output.channelId,destinationId:output.destinationId,name:d?.name})}>{d?.name||'转发目标'}<small>{p?.remoteAddress||p?.listenAddress}:{p?.remotePort||p?.port}</small><Icon name="chevron" size={12}/></button><Status fresh={fresh&&!!row} state={outputDisplayState(row)} disabled={d?.enabled===false}/></div>
                {row ? <><div className="pc-runtime-metrics"><Metric label={row.udp?'本机已发送':'已提交请求'} value={row.udp?.sentDatagrams??row.submittedRequests} unit={row.udp?'数据报':'次'}/><div className="pc-runtime-time"><span>最近{row.udp?'发送':'提交'}</span><time title={fullTime(row.udp?.lastSendTime??row.lastSubmitTime)}>{displayTime(row.udp?.lastSendTime??row.lastSubmitTime)}</time></div></div>
                {!row.udp&&<div className="pc-runtime-output-foot"><span>排队 {count(row.queuedRequests)} 次</span><span>累计失败 {count(row.failedRequests)} 次</span></div>}</> : <p className="pc-runtime-empty">暂无发送观测</p>}
              </div>;
            })}
            {!node.outputs.length && <p className="pc-runtime-empty">此节点没有转发目标</p>}
          </article>
        </div>
        <div className="pc-runtime-footnote">
          {node.outputs.some(output=>destinations.find(d=>d.destinationId===output.destinationId)?.protocol==='udpSender')&&<p><Icon name="info" size={15}/>UDP 无接收确认，本机发送成功不代表远端收到。</p>}
          <details><summary>版本与统计说明</summary><dl><dt>节点</dt><dd>{node.nodeId}</dd><dt>已发布版本</dt><dd>{state.result.revisionId}</dd></dl><p>统计自本次运行装载起累计；端点拒绝包括质量、类型、时标和发送错误，未到达端点的过滤不计入。{!fresh&&'当前数字为上次观测，请勿作为实时状态。'}</p></details>
        </div>
      </div>;
    })}
    </div>
    {selected&&state.result&&<><div className="pc-runtime-backdrop" aria-hidden="true" onClick={()=>setSelected(null)}/><RuntimeTroubleshooting key={`${selected.revisionId}:${selected.channelId}`} target={selected} config={state.config} result={state.result} fresh={(()=>{const o=state.result.nodes.find(n=>n.nodeId===selected.nodeId)?.observation;return o?.status==='current'&&Math.max(clock,performance.now())-state.started<o.validForMillis;})()} onClose={()=>setSelected(null)} onPoints={onPoints} onConfigure={onConfigure} onSessionExpired={onSessionExpired}/></>}
    {!collapsed&&state.result&&!destinations.length&&<p className="pc-runtime-empty">已发布配置没有转发目标。</p>}
  </section>;
}
