import React, {useEffect, useState} from 'react';
import {subscribeAuthorityInvalidation} from '../../shared/lifecycle/authority-events.mjs';
import {EditorDialog} from './ComponentPanels.jsx';
import {SceneSvg} from './SceneSvg.jsx';
import {createElement, validateScene} from './model.mjs';
import {alarmSeverities, historyWindows, panelTitles, resolveComposition} from './scene-composition.mjs';
import './panel-tools.css';

export const panelDragType = 'application/x-powercomm-screen-panel';
const icons = {
  history:<path d="M4 4v22h30M8 19l6-8 6 5 6-10 6 3"/>,
  alarms:<path d="M5 6h2m5 0h20M5 15h2m5 0h20M5 24h2m5 0h20"/>,
  embed:<><rect x="3" y="3" width="30" height="24" rx="2"/><path d="M4 9h28M10 10v16M16 21l10-7m-6 0h6v5"/></>
};
export function PanelTile({type,editable,insert}) {
  return <button type="button" className="sc-symbol-card sc-panel-tile" disabled={!editable} draggable={editable}
    aria-label={panelTitles[type]} onClick={() => insert(type)}
    onDragStart={e => {e.dataTransfer.setData(panelDragType,type);e.dataTransfer.effectAllowed='copy';}}>
    <svg viewBox="0 0 36 30" width="36" height="30" fill="none" stroke="currentColor" strokeWidth="2"
      strokeLinecap="round" strokeLinejoin="round" aria-hidden="true">{icons[type]}</svg><span>{panelTitles[type]}</span>
  </button>;
}

export function createPanel(scene,type,point,snap,layerId) {
  const width = Math.min(scene.width,type === 'alarms' ? 540 : 480);
  const height = Math.min(scene.height,260);
  const align = (v,max) => Math.max(0,Math.min(max,snap ? Math.round(v/scene.gridSize)*scene.gridSize : Math.round(v)));
  const panel = type === 'history' ? {type,minutes:60} : type === 'alarms' ? {type,severity:'all',rows:6,unconfirmed:false} : {type};
  return {...createElement('rectangle',align(point.x-width/2,scene.width-width),align(point.y-height/2,scene.height-height)),
    width,height,panel,layer:Math.min(10000, Math.max(0,...scene.elements.map(e => e.layer))+1),
    ...(layerId === 'base' ? {} : {drawingLayerId:layerId})};
}

export function withPanel(scene,element) {
  const elements = [...scene.elements], index = elements.findIndex(e => e.id === element.id);
  elements[index < 0 ? elements.length : index] = element;
  const next = {...scene,elements}, errors = validateScene(next);
  if (errors.length) throw new Error(errors[0]);
  return next;
}

export function PanelSettings({element,editable,onChange,onEmbed,onBinding}) {
  const p = element.panel, set = patch => onChange({...element,panel:{...p,...patch}});
  return <section className="sc-property-section sc-panel-settings">
    <h3>{panelTitles[p.type]}</h3>
    <label>面板标题<input aria-label="面板标题" maxLength={64} value={element.text} disabled={!editable}
      placeholder={panelTitles[p.type]} onChange={e => onChange({...element,text:e.target.value})}/></label>
    {p.type === 'history' && <>
      <label>时间范围<select aria-label="趋势时间范围" disabled={!editable} value={p.minutes} onChange={e => set({minutes:Number(e.target.value)})}>
        {historyWindows.map(m => <option key={m} value={m}>最近 {m < 60 ? m+' 分钟' : m/60+' 小时'}</option>)}
      </select></label>
      <button type="button" onClick={onBinding}>{element.binding ? '更换趋势点 · '+element.binding.pointId : '绑定趋势点'}</button>
      <p className="sc-field-hint">选择已留史的数值点。运行时读取历史聚合，缺测处断开。</p>
    </>}
    {p.type === 'alarms' && <>
      <div className="sc-field-grid"><label>告警级别<select aria-label="告警级别" disabled={!editable} value={p.severity} onChange={e => set({severity:e.target.value})}>
        {Object.entries(alarmSeverities).map(([k,v]) => <option key={k} value={k}>{v}</option>)}
      </select></label>
      <label>最多行数<select aria-label="告警最多行数" disabled={!editable} value={p.rows} onChange={e => set({rows:Number(e.target.value)})}>
        {Array.from({length:12},(_,i) => <option key={i}>{i+1}</option>)}
      </select></label></div>
      <label className="sc-monitoring-toggle"><input type="checkbox" checked={p.unconfirmed} disabled={!editable}
        onChange={e => set({unconfirmed:e.target.checked})}/>仅看未确认</label>
      <p className="sc-field-hint">运行时只读显示当前用户有权查看的活动告警。</p>
    </>}
    {p.type === 'embed' && <><label>子画面<input value={element.linkScreenId} readOnly/></label>
      <button type="button" disabled={!editable} onClick={onEmbed}>更换子画面</button>
      <p className="sc-field-hint">预览读取草稿，运行读取同一发布版本。单击可打开子画面。</p></>}
  </section>;
}

export function EmbedDialog({scene,element,page,client,onClose,onApply,onExpired}) {
  const targets = page.screens.filter(s => s.screenId !== scene.screenId && !s.collectorNavigation);
  const [id,setId] = useState(element.linkScreenId || targets[0]?.screenId || '');
  const [result,setResult] = useState(null), [retry,setRetry] = useState(0);
  useEffect(() => {
    setResult(null);
    if (!id) return;
    const controller = new AbortController(), {signal} = controller;
    const timer = setTimeout(() => {controller.abort();setResult({id,error:'读取子画面超时。'});},8000);
    async function preview() {
      try {
        const next = withPanel(scene,{...element,linkScreenId:id});
        const graph = await resolveComposition({scene:next,revisionId:page.revisionId,revisionRowVersion:page.revisionRowVersion},client,{signal});
        const children = new Map(graph.documents.slice(1).map(d => [d.scene.screenId,{scene:d.scene,ready:true}]));
        if (!signal.aborted) setResult({id,next,graph,children});
      } catch (error) {
        if (signal.aborted) return;
        setResult({id,error:error.message});
        if (error.status === 401) onExpired?.();
      } finally {clearTimeout(timer);}
    }
    const unsubscribe = subscribeAuthorityInvalidation(() => {
      controller.abort();
      clearTimeout(timer);
      setResult({id,error:'授权已变化，请重新读取。'});
    });
    void preview();
    return () => {unsubscribe();controller.abort();clearTimeout(timer);};
  },[id,scene,element,page,client,retry,onExpired]);
  const current = result?.id === id && result;
  return <EditorDialog title="嵌入子画面" description="预览同一工程的草稿。运行时会按查看人的权限重新加载子画面。"
    action={element.linkScreenId ? '应用更换' : '插入画面'} disabled={!current?.next} onClose={onClose}
    onSubmit={() => {if (current?.next) onApply(current.next);}}>
    <div className="sc-embed-choice">
      <label>目标画面<select aria-label="目标画面" value={id} onChange={e => setId(e.target.value)}>
        {targets.map(s => <option key={s.screenId} value={s.screenId}>{s.name} · {s.screenId}</option>)}
      </select></label>
      {!id ? <p>请先新建并保存另一张普通画面。</p> : current?.error ? <p role="alert">{current.error}
        <button type="button" onClick={() => setRetry(n => n+1)}>重新读取</button></p> : current?.next ? <>
        <div className="sc-embed-preview"><SceneSvg scene={current.children.get(id).scene} panels={{children:current.children}} hideNavigation/></div>
        <p>组合后共 {current.graph.children} 个子画面 · {current.graph.points} 个订阅点 · {current.graph.histories} 个历史趋势 · {current.graph.alarms} 个告警列表</p>
      </> : <p role="status">正在检查画面引用…</p>}
    </div>
  </EditorDialog>;
}
