import {LivePowerTrace} from './LivePowerTrace.jsx';
import {EnergyDetail, EnergySummary} from './TopologyView.jsx';
import {usePublishedPanels} from './useScenePanels.jsx';
import {panelTitles} from './scene-composition.mjs';
import {CollectorRuntime} from './CollectorRuntime.jsx';
import React, {useEffect, useMemo, useRef, useState} from 'react';
import {createScadaRequester} from '../../shared/http/scada-http.mjs';
import {createScreenClient} from './client.mjs';
import {subscribeScene} from './live.mjs';
import {equipmentStatuses, sceneBindingDisplayRows} from './equipment-status.mjs';
import {collectBindings, displayState, kinds} from './model.mjs';
import {fitZoom} from './geometry.mjs';
import {sceneCanvasHeight} from './scene-viewport.mjs';
import {statusLabel, qualityLabel, formatPointTime, exactPointTime, pointKindLabel, usesValueLegend} from './presentation.mjs';
import {SceneSvg} from './SceneSvg.jsx';
import {SceneNavigation} from './SceneNavigation.jsx';
import {Icon} from './ScreenUI.jsx';
import {advanceMeasurementReadings} from './measurements.mjs';
import {ArrowsOut, PencilSimple} from '@phosphor-icons/react';
import './screens.css';
import './central-runtime.css';
const bindingKey = binding => JSON.stringify([binding.nodeId, binding.pointId]);
const validId = id => /^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$/.test(id);
const kindLabels = Object.fromEntries(kinds.map(({kind, label}) => [kind, label]));
export function ScreenRuntime({context}) {
  const [projectId,setProjectId]=useState(''), [projects,setProjects]=useState([]), [directoryNote,setDirectoryNote]=useState('');
  const [paint,setPaint]=useState(null);
  const [synchronized,setSynchronized]=useState(null);
  const [collectorDevice,setCollectorDevice]=useState('');
  const [selected,setSelected]=useState(''), [page,setPage]=useState(null), [document,setDocument]=useState(null), [readings,setReadings]=useState({});
  const [message,setMessage]=useState('正在核验工程状态并读取已发布画面。'), [busy,setBusy]=useState(false), [failure,setFailure]=useState(false);
  const [zoom,setZoom]=useState(1), [fitted,setFitted]=useState(true), [foreground,setForeground]=useState(!globalThis.document.hidden);
  const [sidebar,setSidebar]=useState(true), [focus,setFocus]=useState(false), [activeElement,setActiveElement]=useState(''), [query,setQuery]=useState(''), [lastUpdated,setLastUpdated]=useState(null);
  const request=useRef(0), abort=useRef(null), callbacks=useRef(context), sceneRef=useRef(document), projectRef=useRef(projectId), autoRead=useRef(''), viewport=useRef(null), previousReadings=useRef({});
  callbacks.current=context;sceneRef.current=document;projectRef.current=projectId;
  useEffect(()=>{
    if(typeof context.projectId==='string'&&context.projectId!==projectRef.current){autoRead.current=context.projectId;setProjectId(context.projectId);}
  },[context.projectId]);
  useEffect(()=>{
    if(context.visible&&projectId)callbacks.current.onProjectChanged?.(projectId);
  },[projectId,context.visible]);
  const client=useMemo(()=>createScreenClient({projectId}),[projectId]);
  function error(reason) {
    setFailure(true);setMessage(reason.message||'画面暂不可用，请重新读取。');setDocument(null);setReadings({});setLastUpdated(null);
    if(reason.status===401)callbacks.current.onSessionExpired?.();
  }
  useEffect(()=>{
    const visibility=()=>{setForeground(!globalThis.document.hidden);setReadings({});setLastUpdated(null);};
    globalThis.document.addEventListener('visibilitychange',visibility);
    return()=>globalThis.document.removeEventListener('visibilitychange',visibility);
  },[]);
  useEffect(()=>()=>{request.current++;abort.current?.abort();},[]);
  // The directory is server-authorized. Users without project.read can still
  // enter an ID and read through the independently authorized screens endpoint.
  useEffect(()=>{
    if(!context.visible||!foreground||context.embeddedShell)return;
    let stopped=false;const controller=new AbortController();const requester=createScadaRequester();
    void requester('/api/v1/projects?limit=20',{signal:controller.signal}).then(result=>{
      if(stopped)return;
      if(result.schemaVersion!=='1'||!Array.isArray(result.projects))throw new Error('工程目录格式异常。');
      const authorized=result.projects.filter(item=>item&&validId(item.projectId)&&typeof item.name==='string');
      setProjects(authorized);setDirectoryNote(result.nextAfterProjectId?'工程上下文不唯一，请联系管理员核查。':'');
      if(!projectRef.current&&authorized.length===1&&!result.nextAfterProjectId){autoRead.current=authorized[0].projectId;setProjectId(authorized[0].projectId);}
    }).catch(reason=>{
      if(stopped)return;setProjects([]);
      if(reason.status===401){callbacks.current.onSessionExpired?.();return;}
      setDirectoryNote(reason.status===403?'无法核验工程访问范围，请检查权限后重试。':'工程状态暂不可用，请重新读取。');
    });
    return()=>{stopped=true;controller.abort();};
  },[context.visible,foreground,context.embeddedShell]);
  useEffect(()=>{
    request.current++;abort.current?.abort();setBusy(false);setDocument(null);setPage(null);setSelected('');setReadings({});setLastUpdated(null);setActiveElement('');setQuery('');setFailure(false);setMessage('选择已发布画面，开始运行监视。');
    if(autoRead.current===projectId&&projectId){autoRead.current='';void list();}
  },[projectId]);
  function applyDocument(result,id,preserveView=false){
    setSelected(id);
    if(!sceneRef.current||JSON.stringify(result)!==JSON.stringify(sceneRef.current)){
      // A new active revision must never briefly render the previous revision's
      // confirmed readings before the subscription effect has cleaned them up.
      setReadings({});setLastUpdated(null);setDocument(result);
      if(!preserveView){setActiveElement('');setQuery('');setFitted(true);}
    }
    setFailure(false);setMessage('已发布画面已就绪。');
  }
  async function list(event){
    event?.preventDefault();if(!context.visible||!foreground)return;
    if(!validId(projectId)){setFailure(true);setMessage('请输入有效工程 ID。');return;}
    abort.current?.abort();abort.current=new AbortController();const n=++request.current;
    setBusy(true);setFailure(false);setDocument(null);setPage(null);setReadings({});setLastUpdated(null);setSelected('');
    try{
      const result=await client.list(true,abort.current.signal);if(n!==request.current)return;
      setPage(result);setMessage(result.screens.length?'选择已发布画面。':'当前工程尚无已发布画面。请在配置与维护中创建画面，并随工程发布。');
      if(result.screens.length===1||(context.autoSelectFirst&&result.screens.length>0)){const detail=await client.get(result.screens[0].screenId,true,abort.current.signal);if(n===request.current)applyDocument(detail,result.screens[0].screenId);}
    }catch(reason){if(n===request.current)error(reason);}finally{if(n===request.current)setBusy(false);}
  }
  async function load(id,quiet=false,deviceKey='',peerId=''){
    if(!quiet)setCollectorDevice(deviceKey);
    if(!id||!context.visible||!foreground)return;
    abort.current?.abort();abort.current=new AbortController();const n=++request.current;
    if(!quiet){setBusy(true);setDocument(null);setReadings({});setLastUpdated(null);}
    try{const result=await client.get(id,true,abort.current.signal);if(n===request.current){
      applyDocument(result,id,quiet);
      if (peerId && result.scene.elements.some(e=>e.id===peerId && e.electrical?.role==='port')) setActiveElement(peerId);
    }}
    catch(reason){if(n===request.current)error(reason);}finally{if(n===request.current)setBusy(false);}
  }
  // Visibility restoration reauthorizes the published scene before subscribing;
  // cached grants cannot resume an existing connection.
  useEffect(()=>{
    if(!context.visible||!foreground){request.current++;abort.current?.abort();setBusy(false);setDocument(null);setReadings({});setLastUpdated(null);return;}
    if(selected&&page?.projectId===projectId)void load(selected,true);
    const timer=setInterval(()=>{if(selected&&page?.projectId===projectId)void load(selected,true);},10000);
    return()=>clearInterval(timer);
  },[context.visible,foreground,client,selected]);
  useEffect(()=>{
    if(!document||document.scene.collector||!context.visible||!foreground)return;
    setReadings({});setLastUpdated(null);previousReadings.current={};
    return subscribeScene(document,(next,ready)=>{
      setSynchronized(ready ? document : null);
      const advanced=Object.entries(next).some(([key,item])=>{
        const previous=previousReadings.current[key]?.state;
        return item.confirmed&&(item.state?.point!==previous?.point||item.state?.availability!==previous?.availability);
      });
      const displayed=advanceMeasurementReadings(previousReadings.current,next);
      previousReadings.current=displayed;setReadings(displayed);
      if(advanced)setLastUpdated(new Date());
      else if(!Object.keys(next).length)setLastUpdated(null);
    },error);
  },[document,context.visible,foreground]);
  const scene=document?.scene;
  useEffect(()=>{
    const canvas=viewport.current;if(!scene||!canvas||!fitted)return;
    const resize=()=>setZoom(fitZoom({...scene,height:sceneCanvasHeight(scene,true)},canvas.clientWidth,canvas.clientHeight,24));resize();
    const observer=new ResizeObserver(resize);observer.observe(canvas);return()=>observer.disconnect();
  },[scene,fitted,sidebar,focus]);
  const bindings=scene?collectBindings(scene):[];
  const panelsEnabled = scene && !scene.collector && foreground && context.visible &&
    (!bindings.length || synchronized === document) && (paint === true || scene.elements.some(e => e.panel || e.electrical));
  const panels = usePublishedPanels(panelsEnabled ? document : null,client,context.onSessionExpired,readings,paint);
  const rows=scene?sceneBindingDisplayRows(scene,readings):[];
  const current=rows.filter(row=>row.reading?.confirmed&&row.reading.state?.availability==='current').length;
  const abnormal=rows.filter(row=>row.reading?.confirmed&&row.reading?.state?.point&&row.state.status!=='current').length;
  const valid=rows.filter(row=>row.state.status==='current').length;
  const active=scene?.elements.find(element=>element.id===activeElement);
  const activeStatuses=active?equipmentStatuses(active,readings):{};
  const activeReading=active?.binding?readings[bindingKey(active.binding)]:null;
  const activeState=active?displayState(active,activeReading?.state,activeReading?.confirmed??false):null;
  const shown=rows.filter(row=>`${row.element.text} ${row.binding.pointId} ${row.binding.nodeId}`.toLowerCase().includes(query.toLowerCase()));
  const connectionText=!foreground||!context.visible?'已暂停 · 返回后重新同步':bindings.length===0?(panels.topology?'拓扑监视':panelsEnabled?'运行面板':'静态场景'):current===bindings.length?(abnormal?'已同步 · 请核查质量':'实时同步'):synchronized === document?'已同步 · 部分点位不可用':'正在同步';
  function selectElement(event,element){
    event?.stopPropagation();
    if(element.electrical?.role === 'port'){
      setActiveElement(element.id);setSidebar(true);return;
    }
    if(element.panel?.type === 'embed' && event?.type === 'pointerdown')return;
    if(element.linkScreenId&&!element.binding&&!Object.keys(element.statusBindings||{}).length){
      if(!busy&&element.linkScreenId!==selected)void load(element.linkScreenId);
      return;
    }
    setActiveElement(element.id);setSidebar(true);
  }
  function adjustZoom(factor){setFitted(false);setZoom(value=>Math.max(.05,Math.min(3,value*factor)));}
  function fit(){setFitted(true);if(scene&&viewport.current)setZoom(fitZoom({...scene,height:sceneCanvasHeight(scene,true)},viewport.current.clientWidth,viewport.current.clientHeight,24));}
  if(scene?.collector)return <CollectorRuntime document={document} page={page} visible={context.visible&&foreground} initialDeviceKey={collectorDevice} onLoad={(id,key)=>void load(id,false,key)} onReload={()=>void load(selected)} central={context.business==='central'} onConfigure={context.onOpenScreenConfiguration}/>;
  if(context.business==='central')return <section className={`central-diagram-page${focus?' central-diagram-expanded':''}`} aria-label="已发布接线图">
    {page?.screens.length>0&&<header className="central-diagram-head"><div><strong>{scene?.name||'选择接线图'}</strong><span>已发布画面</span></div><div className="central-diagram-actions"><label>画面 <select aria-label="已发布画面" value={selected} disabled={busy} onChange={event=>void load(event.target.value)}><option value="">选择画面</option>{page.screens.map(item=><option key={item.screenId} value={item.screenId}>{item.name}</option>)}</select></label>{scene&&<button type="button" aria-pressed={focus} onClick={()=>setFocus(value=>!value)}><ArrowsOut size={16}/>{focus?'恢复大小':'放大画面'}</button>}{context.onOpenScreenConfiguration&&<button type="button" onClick={context.onOpenScreenConfiguration}><PencilSimple size={16}/>接线图配置</button>}</div></header>}
    {failure?<div className="central-diagram-empty"><h2>画面暂不可用</h2><p role="alert">{message}</p><button type="button" disabled={busy} onClick={()=>void list()}>重新读取</button></div>:busy||!page?<div className="central-diagram-empty" role="status">正在读取已发布画面…</div>:!page.screens.length?<div className="central-diagram-empty"><h2>暂无可查看的画面</h2><p>先配置接线图并随工程发布，发布后即可在这里查看。</p>{context.onOpenScreenConfiguration&&<button type="button" onClick={context.onOpenScreenConfiguration}>前往接线图配置</button>}</div>:scene?<div className="central-diagram-card"><div className="central-diagram-stage"><div className="central-diagram-canvas" ref={viewport} style={{background:scene.background}}><SceneSvg scene={scene} readings={readings} panels={panels} zoom={zoom} selection={activeElement?[activeElement]:[]} hideNavigation onElementPointer={selectElement} onElementActivate={selectElement} onCanvasPointer={()=>setActiveElement('')}/></div><SceneNavigation scene={scene} disabled={busy} onNavigate={id=>void load(id)}/><div className="central-diagram-tools"><span>{connectionText}</span>
        <button type="button" aria-pressed={!!panels.topology} onClick={() => setPaint(!panels.topology)}>带电着色</button><button type="button" onClick={()=>adjustZoom(1/1.2)} aria-label="缩小画布">−</button><span>{Math.round(zoom*100)}%</span><button type="button" onClick={()=>adjustZoom(1.2)} aria-label="放大画布">＋</button><button type="button" onClick={fit}>适应画面</button><button type="button" onClick={()=>void load(selected)}>重新同步</button></div></div><aside className="central-diagram-details" aria-live="polite"><EnergySummary report={panels.topology} screenId={scene.screenId} select={setActiveElement}/>
      <h2>装置详情</h2><EnergyDetail report={panels.topology} scene={scene} element={active}/>
      {active && document.revisionId && panels.topology?.screens.get(scene.screenId)?.has(active.id) &&
        <LivePowerTrace key={JSON.stringify([scene.projectId,document.revisionId,scene.screenId,document.rowVersion])}
          documents={panels.powerDocuments} topology={panels.topology} elementId={active.id} viewport={viewport}/>}
      {active?<><h3>{active.text||panelTitles[active.panel?.type]||kindLabels[active.kind]||active.id}</h3>{active.binding?<><div className="central-diagram-value">{activeState.text||'—'}</div><p>{statusLabel(activeState.status)} · {qualityLabel(activeState.quality)}</p><p>接收时间：{formatPointTime(activeState.receivedTime)}</p>{context.onOpenHistory&&<button type="button" onClick={()=>context.onOpenHistory({projectId,nodeId:active.binding.nodeId,pointId:active.binding.pointId})}>查看历史数据</button>}</>:<p>{active.panel?.type === 'alarms' ? '显示当前授权范围内的活动告警。' :
        active.electrical?.role === 'port' ? (panels.children?.get(active.linkScreenId)?.ready ? '跨图接线已同步。' : '对端未同步，跨图状态待核实。') : '该图元尚未关联点位。'}</p>}{Object.entries(activeStatuses).map(([role,state])=><p key={role}>{state.label}：{state.text} · {qualityLabel(state.quality)}</p>)}{active.linkScreenId&&<button type="button" disabled={busy || active.electrical?.role === 'port' && !panels.children?.get(active.linkScreenId)?.ready} onClick={()=>void load(active.linkScreenId,false,'',active.electrical?.peerId)}>打开关联画面</button>}</>:<p>选择画面中的装置或点位，查看实时状态和数据质量。</p>}</aside></div>:<div className="central-diagram-empty"><h2>请选择画面</h2><p>从上方列表选择已发布画面。</p></div>}
  </section>;
  return <section className={`sc-app sc-runtime${focus?' sc-runtime-focus':''}`} aria-label="已发布监控画面">
    <header className="sc-runtime-heading"><div><span className="sc-runtime-breadcrumb">运行监控 / 图形画面</span><h2>监控画面</h2></div><span className="sc-runtime-badge"><Icon name="monitor" size={15}/>运行只读</span></header>
    <form className="sc-runtime-toolbar" onSubmit={list}>
      <button className="sc-primary" disabled={busy||!context.visible} aria-label="读取已发布画面"><Icon name="refresh" size={15}/>{busy?'读取中…':'读取画面'}</button>
      <label className="sc-runtime-screen-select">已发布画面<select aria-label="已发布画面" value={selected} disabled={!page||busy} onChange={event=>void load(event.target.value)}><option value="">选择画面</option>{selected&&scene&&!page?.screens.some(item=>item.screenId===selected)&&<option value={selected}>{scene.name}</option>}{page?.screens.map(item=><option key={item.screenId} value={item.screenId}>{item.name}</option>)}</select></label>
      {scene&&<><button type="button" disabled={busy} aria-label="重新同步" title="重新读取已发布画面并同步点值" onClick={()=>void load(selected)}><Icon name="refresh" size={16}/>重新同步</button><button type="button" aria-pressed={focus} onClick={()=>setFocus(value=>!value)}><Icon name={focus?'back':'expand'} size={16}/>{focus?'退出专注':'专注画面'}</button></>}
    </form>
    {(failure||!scene)&&<p role={failure?'alert':'status'} className={failure?'sc-message sc-error':'sc-message'}>{message}</p>}
    {!scene&&!context.embeddedShell&&directoryNote&&<p className="sc-runtime-directory-note">{directoryNote}</p>}
    {scene?<>
      <div className="sc-runtime-metrics" aria-label="画面运行概览">
        <div className="sc-runtime-metric" data-tone="normal"><Icon name="monitor" size={18}/><strong>{current}<small> / {bindings.length}</small></strong><span>点位已同步</span></div>
        <div className="sc-runtime-metric" data-tone="waiting"><Icon name="history" size={18}/><strong>{bindings.length-current}</strong><span>待同步 / 陈旧</span></div>
        <div className="sc-runtime-metric" data-tone={abnormal?'warning':'normal'}><Icon name="layers" size={18}/><strong>{abnormal}</strong><span>待核查质量 / 状态</span></div>
        <div className="sc-runtime-metric" data-tone="normal"><Icon name="layers" size={18}/><strong>{scene.elements.length}</strong><span>场景图元</span></div>
      </div>
      <div className="sc-runtime-body" data-sidebar={sidebar?'open':'closed'}>
        <div className="sc-runtime-stage" data-navigation={scene.navigation?.placement}>
          <div className="sc-runtime-stage-header"><div><strong>{scene.name}</strong></div><div><span className="sc-runtime-connection" data-current={valid===bindings.length&&bindings.length>0}>{connectionText}</span><button type="button" title={sidebar?'收起点值明细':'显示点值明细'} aria-label={sidebar?'收起点值明细':'显示点值明细'} aria-pressed={sidebar} onClick={()=>setSidebar(value=>!value)}><Icon name="layers" size={17}/></button></div></div>
          <div ref={viewport} className="sc-canvas sc-runtime-canvas" style={{background:scene.background}}><SceneSvg scene={scene} readings={readings} panels={panels} zoom={zoom} selection={activeElement?[activeElement]:[]} hideNavigation onElementPointer={selectElement} onElementActivate={selectElement} onCanvasPointer={()=>setActiveElement('')}/></div>
          <SceneNavigation scene={scene} disabled={busy} onNavigate={id=>void load(id)}/>
          <div className="sc-runtime-zoom" aria-label="监控画布缩放"><button type="button" aria-label="缩小监控画面" onClick={()=>adjustZoom(1/1.2)}><Icon name="zoomOut" size={17}/></button><span>{Math.round(zoom*100)}%</span><button type="button" aria-label="放大监控画面" onClick={()=>adjustZoom(1.2)}><Icon name="zoomIn" size={17}/></button><button type="button" aria-pressed={fitted} aria-label="适应监控画布" onClick={fit}><Icon name="fit" size={17}/>适应画布</button></div>
        </div>
        {sidebar&&<aside className="sc-runtime-sidebar" aria-label="点值明细">
          <div className="sc-runtime-sidebar-header"><h3>点值明细 <span>{bindings.length}</span></h3><button type="button" aria-label="关闭点值明细" onClick={()=>setSidebar(false)}><Icon name="close" size={16}/></button></div>
          <label className="sc-runtime-point-search"><Icon name="search" size={16}/><input aria-label="搜索画面点位" placeholder="搜索名称、逻辑点或节点" value={query} onChange={event=>setQuery(event.target.value)}/></label>
          <div className="sc-runtime-point-list">{shown.map(({binding,element,state})=><button type="button" className="sc-runtime-point" key={bindingKey(binding)} aria-pressed={activeElement===element.id} onClick={()=>setActiveElement(element.id)}><div><strong>{element.text||binding.pointId}</strong><span className="sc-quality-chip" data-status={state.status}>{statusLabel(state.status)}</span></div><div><small>{binding.pointId}</small><span className="sc-runtime-point-value" data-status={state.status}>{state.text||'—'}</span></div></button>)}{!shown.length&&<p className="sc-runtime-list-empty">{bindings.length?'没有匹配的点位。':'此画面尚未绑定点位。'}</p>}</div>
          <div className="sc-runtime-detail">{active?<>
            <span className="sc-runtime-detail-eyebrow">{kindLabels[active.kind]||'图元'}详情</span><h4>{active.text||panelTitles[active.panel?.type]||kindLabels[active.kind]||active.id}</h4>
            {active.binding?<><span className="sc-quality-chip" data-status={activeState.status}>{statusLabel(activeState.status)}</span><div className="sc-runtime-detail-value" data-status={activeState.status}>{activeState.text||'—'}</div>
              {activeState.status!=='current'&&<p className="sc-runtime-value-note">{activeReading?.state?.point?'该数值仅供核查，当前不可视为有效实时值。':'尚未取得经实时订阅确认的值。'}</p>}
              <dl><dt>逻辑点 ID</dt><dd>{active.binding.pointId}</dd><dt>来源节点</dt><dd>{active.binding.nodeId}</dd><dt>数值类型</dt><dd>{pointKindLabel(activeReading?.state?.point?.value?.kind)}</dd><dt>质量</dt><dd>{qualityLabel(activeState.quality)}</dd>
                {activeState.quality?.raw&&<><dt>协议原始质量</dt><dd>{activeState.quality.raw.protocol} · {activeState.quality.raw.bits}</dd></>}
                <dt>源时间</dt><dd>{formatPointTime(activeState.sourceTime)}<small>{exactPointTime(activeState.sourceTime)}</small></dd><dt>接收时间</dt><dd>{formatPointTime(activeState.receivedTime)}<small>{exactPointTime(activeState.receivedTime)}</small></dd></dl>
              {context.onOpenHistory&&<button type="button" onClick={()=>context.onOpenHistory({projectId,nodeId:active.binding.nodeId,pointId:active.binding.pointId})}><Icon name="history" size={16}/>查看历史</button>}
            </>:<p className="sc-runtime-value-note">主体图元未配置点位绑定。</p>}
            {Object.entries(activeStatuses).map(([role,state])=><details key={role} className="sc-runtime-status-detail"><summary>{state.label} · {state.text}</summary><dl>
              <dt>逻辑点</dt><dd>{active.statusBindings[role].pointId}</dd><dt>来源节点</dt><dd>{active.statusBindings[role].nodeId}</dd>
              <dt>质量</dt><dd>{qualityLabel(state.quality)}</dd><dt>源时间</dt><dd>{formatPointTime(state.sourceTime)}</dd><dt>接收时间</dt><dd>{formatPointTime(state.receivedTime)}</dd>
            </dl></details>)}
            {active.linkScreenId&&<button type="button" disabled={busy} onClick={()=>void load(active.linkScreenId,false,'',active.electrical?.peerId)}><Icon name="link" size={16}/>打开关联画面</button>}
          </>:<div className="sc-runtime-detail-placeholder"><Icon name="monitor" size={28}/><strong>选择图元查看详情</strong><p>点击画面图元或点值列表，查看状态、质量及来源时间。</p></div>}</div>
        </aside>}
      </div>
      <footer className="sc-runtime-foot"><div className="sc-runtime-legend" aria-label="内置状态图例">{usesValueLegend(scene)?<><span>当前有效</span><span data-state="invalid">陈旧 / 待同步 / 无效</span><small>数值含义按工程映射显示</small></>:<><span data-state="closed">合位</span><span data-state="open">分位</span><span data-state="invalid">待同步 / 无效</span><small>内置配色，图元可自定义映射</small></>}</div><div className="sc-runtime-sync"><span>{lastUpdated?`最近更新 ${lastUpdated.toLocaleTimeString('zh-CN',{hour12:false})}`:bindings.length?'等待实时确认':'静态场景'}</span><details><summary>发布信息</summary><span>已发布修订 {document.revisionId}</span><span>场景版本 {document.rowVersion}</span></details></div></footer>
    </>:<div className="sc-runtime-empty"><Icon name="monitor" size={44}/><h3>{busy?'正在读取已发布画面':failure?'画面暂不可用':page&&!page.screens.length?'尚无已发布画面':'开始查看监控画面'}</h3><p>{failure?'请根据上方提示处理后重新读取。':page&&!page.screens.length?'在配置与维护中创建画面，随工程发布后即可在此查看。':context.embeddedShell?'选择已发布画面，设备状态与点位数据将按当前权限同步。':'选择已发布画面，设备状态与点位数据将按当前权限同步。'}</p><span>监控图 · 电气接线图 · 点值与质量</span></div>}
  </section>;
}
