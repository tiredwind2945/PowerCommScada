import React, {useEffect, useMemo, useState} from 'react';
import {subscribeAuthorityInvalidation} from '../../shared/lifecycle/authority-events.mjs';
import {EditorDialog} from './ComponentPanels.jsx';
import {SceneSvg} from './SceneSvg.jsx';
import {EnergyLegend, EnergyDetail} from './TopologyView.jsx';
import {analyzeTopology, switchKinds} from './electrical-graph.mjs';
import {nodeTypes,sourceTypes,numbers,portLabel,voltageLabel,canConnect,eligible,portOf} from './electrical-model.mjs';
import {configureElectrical,portBatch} from './electrical-edit.mjs';
import {loadPortImpact} from './station-data.mjs';
import {resolveComposition} from './scene-composition.mjs';
import {kinds} from './model.mjs';
import {editorLayers} from './drawing-layers.mjs';

const names = new Map(kinds.map(k => [k.kind,k.label]));
const label = e => (e.text || names.get(e.kind))+' · '+(e.binding?.pointId || e.id);
const rootDoc = (scene,page,rowVersion) => ({scene,rowVersion,revisionId:page.revisionId,revisionRowVersion:page.revisionRowVersion});

export function ElectricalActions({scene,element,open,editable}) {
  if (!eligible(scene,element)) return null;
  const linked = portOf(element), a = element.electrical;
  return <section className="sc-property-section sc-energy-actions">
    <h3>电气拓扑</h3>
    {a && <p>{{source:'电源',node:'节点',port:'跨图端口'}[a.role]} · {voltageLabel(a.voltageV)} · {portLabel(a.terminal)}{linked && ' → '+element.linkScreenId}</p>}
    <div>
      {!linked && <button type="button" disabled={!editable} onClick={() => open('electrical',element)}>电气属性</button>}
      {(linked || canConnect(scene,element)) && <button type="button" disabled={!editable}
        onClick={() => open('ports',element)}>跨图接线</button>}
    </div>
  </section>;
}

function Terminal({name,element,value,change,locked}) {
  return <label>{name}<select aria-label={name} value={value} disabled={locked || numbers(element.kind).length === 1}
    onChange={e => change(Number(e.target.value))}>{numbers(element.kind).map(n =>
      <option key={n} value={n}>{portLabel(n)}</option>)}</select></label>;
}

export function ElectricalDialog({scene,element,onClose,onApply}) {
  const a = element.electrical;
  const [role,setRole] = useState(a?.role || (nodeTypes.includes(element.kind) ? 'node':'source'));
  const [terminal,setTerminal] = useState(a?.terminal ?? numbers(element.kind)[0]);
  const [voltage,setVoltage] = useState(String(a?.voltageV ?? ''));
  const [threshold,setThreshold] = useState(String(a?.threshold ?? ''));
  const [error,setError] = useState('');
  const source = role === 'source';
  const compatible = !source || !element.binding || element.binding.property === 'value';
  function apply() {
    try {
      const settings = role === 'none' ? null : {role,terminal,voltageV:Number(voltage),...(source && {threshold:Number(threshold)})};
      onApply(configureElectrical(scene,element.id,settings));
    } catch (e) {setError(e.message);}
  }
  return <EditorDialog title="电气属性" description={label(element)} onClose={onClose} onSubmit={apply}
    disabled={!compatible || role !== 'none' && (!voltage || source && !threshold || !!element.linkScreenId)} action="应用属性">
    <div className="sc-electrical-fields">
      <label>电气角色<select aria-label="电气角色" value={role} onChange={e => setRole(e.target.value)}>
        {nodeTypes.includes(element.kind) && <option value="node">电气节点</option>}
        {sourceTypes.includes(element.kind) && <option value="source">电源</option>}
        <option value="none">清除电气属性</option>
      </select></label>
      {role !== 'none' && <>
        <Terminal name="关联端子" element={element} value={terminal} change={setTerminal}/>
        <label>额定电压（V）<input type="number" required min="1" max="2000000" step="1" value={voltage}
          aria-label="额定电压" placeholder="按设计值填写" onChange={e => setVoltage(e.target.value)}/></label>
      </>}
      {source && <label>带电阈值{element.binding?.unit && '（'+element.binding.unit+'）'}<input aria-label="带电阈值"
        type="number" required min="0" max="1000000000000" step="any" value={threshold} onChange={e => setThreshold(e.target.value)}/></label>}
    </div>
    {source && <p className="sc-energy-note">电源主绑定的有效原始量测大于阈值时，按该端子供电推算。请在“绑定”中选择电压量测。未绑定或品质不可靠时显示未知。</p>}
    {element.linkScreenId && role !== 'none' && <p className="sc-energy-warning">请先移除普通画面跳转。</p>}
    {!compatible && <p role="alert">请先解除状态绑定或改为数值绑定。</p>}
    {error && <p role="alert">{error}</p>}
  </EditorDialog>;
}

function usePreview(load,onExpired,timeout=10000) {
  const [state,set] = useState(null);
  useEffect(() => {
    if (!load) return;
    const controller = new AbortController(), {signal} = controller;
    const fail = error => {controller.abort();set({load,error});};
    const timer = setTimeout(() => fail('读取画面超时，请关闭后重试。'),timeout);
    const off = subscribeAuthorityInvalidation(() => {clearTimeout(timer);fail('授权已变化，请重新读取。');});
    void load(signal).then(value => {
      if (!signal.aborted) set({load,value});
    }).catch(e => {
      if (signal.aborted) return;
      fail(e.message);
      if (e.status === 401) onExpired?.();
    }).finally(() => clearTimeout(timer));
    return () => {controller.abort();clearTimeout(timer);off();};
  },[load,onExpired,timeout]);
  return state?.load === load ? state : {};
}

function PortImpactList({report}) {
  return <section className="sc-port-impact">
    <strong>影响范围 · {report.impacts.length} 张</strong>
    <p>从本图经跨图端口可达的其他画面　{report.before} → {report.after} 张</p>
    <div>
      {report.impacts.map(item=><div key={item.screenId}>
        <b>{item.kind==='direct'?'直接修改':item.kind==='port'?'跨图端口':'嵌入父图'}</b>
        <span>{item.path.join(' → ')}</span>
        {item.change && <em>{item.change}</em>}
      </div>)}
    </div>
    <small>只分析图纸连接关系。现场带电状态需另行核对。</small>
  </section>;
}

export function PortDialog({scene,page,client,element,rowVersion,dirty,busy,onClose,onBatch,onExpired}) {
  const disconnect = portOf(element);
  const targets = page.screens.filter(s => s.screenId !== scene.screenId && !s.collectorNavigation &&
    (!disconnect || s.screenId === element.linkScreenId));
  const [target,setTarget] = useState(targets[0]?.screenId || '');
  const [peer,setPeer] = useState('');
  const [terminal,setTerminal] = useState(element.electrical?.terminal ?? numbers(element.kind)[0]);
  const [pin,setPin] = useState(null);
  const [voltage,setVoltage] = useState('');
  const [error,setError] = useState('');
  const mustSave = dirty || rowVersion === '0';
  const load = useMemo(() => target && !mustSave ? async signal => {
    const doc = await client.get(target,false,signal);
    if (doc.scene.screenId !== target || doc.scene.projectId !== scene.projectId || doc.revisionId !== page.revisionId ||
        doc.revisionRowVersion !== page.revisionRowVersion || doc.scene.collector) throw new Error('对端画面或版本不匹配，请重新读取草稿。');
    const locked = editorLayers(doc.scene).protectedIds;
    const options = doc.scene.elements.filter(e => !locked.has(e.id) &&
      (disconnect ? e.id === element.electrical.peerId : canConnect(doc.scene,e)));
    return {doc,options};
  } : null,[target,mustSave,page,client,scene,element,disconnect]);
  const {value,error:failure} = usePreview(load,onExpired);
  const other = value?.options.find(e => e.id === peer) || value?.options[0];
  const peerPin = other?.electrical?.terminal ?? pin ?? (other && numbers(other.kind)[0]);
  const lockedV = element.electrical?.voltageV ?? other?.electrical?.voltageV;
  const volts = lockedV ?? voltage;
  const mismatch = element.electrical && other?.electrical && element.electrical.voltageV !== other.electrical.voltageV;
  const [review,show]=useState(false);
  const choose = id => {show(false);setPeer(id);setPin(null);setError('');};
  const updates=useMemo(()=>{
    if (!other || !volts || mismatch || mustSave) return null;
    try {
      return portBatch(rootDoc(scene,page,rowVersion),value.doc,{id:element.id,peerId:other.id,
        terminal,peerTerminal:peerPin,voltageV:Number(volts),disconnect});
    } catch (e) {return {error:e.message};}
  },[scene,page,rowVersion,value,element,other,terminal,peerPin,volts,disconnect,mismatch,mustSave]);
  const readImpact=useMemo(()=>review && Array.isArray(updates) ?
    signal=>loadPortImpact(client,page,updates,signal) : null,[client,page,updates,review]);
  const impact=usePreview(readImpact,onExpired,60000);
  const disabled=busy || !Array.isArray(updates) || review && !impact.value;
  async function apply() {
    if (disabled) return;
    try {
      await onBatch(updates);
    } catch (e) {setError(e.message);}
  }
  return <EditorDialog title="跨图接线" description="同时保存两张画面的草稿。运行画面随工程发布切换，解除接线后两端保留为电气节点。"
    onClose={() => {if (!busy) onClose();}} onSubmit={apply} disabled={disabled}
    action={disconnect ? '解除接线并保存两图' : '连接并保存两图'}>
    <div className="sc-port-editor">
      <strong>{scene.name} · {label(element)}</strong>
      {mustSave ? <p role="alert">请先保存当前草稿，再建立或解除跨图接线。</p> :
        !target ? <p>请先保存另一张包含母线、分支节点或接线端子的画面。</p> : <>
        <div className="sc-electrical-fields" onChangeCapture={()=>show(false)}>
          <label>对端画面<select aria-label="对端画面" disabled={busy || disconnect} value={target}
            onChange={e => {setTarget(e.target.value);choose('');}}>
            {targets.map(s => <option key={s.screenId} value={s.screenId}>{s.name} · {s.screenId}</option>)}</select></label>
          {other && <label>对端图元<select aria-label="对端图元" value={other.id} disabled={busy || disconnect} onChange={e => choose(e.target.value)}>
            {value.options.map(e => <option key={e.id} value={e.id}>{label(e)}</option>)}</select></label>}
          <Terminal name="本图端子" element={element} value={terminal} change={setTerminal} locked={!!element.electrical || busy}/>
          {other && <Terminal name="对端端子" element={other} value={peerPin} change={setPin} locked={!!other.electrical || busy}/>}
          <label>额定电压（V）<input aria-label="接线额定电压" type="number" min="1" max="2000000" step="1" required
            value={volts} readOnly={!!lockedV || busy} onChange={e => setVoltage(e.target.value)}/></label>
        </div>
        {failure ? <p role="alert">{failure}</p> : !value ? <p role="status">正在校验对端草稿…</p> :
          !other ? <p>没有可用端口，请核对图层、端口占用和图元类型。</p> :
            <div className="sc-port-preview"><SceneSvg scene={value.doc.scene} selection={[other.id]} hideNavigation
              isElementInteractive={e => value.options.includes(e) && !busy} onElementActivate={(_,e) => choose(e.id)}/></div>}
        {mismatch && <p role="alert">两端额定电压不同，不能直接接线。</p>}
        {updates?.error && <p role="alert">{updates.error}</p>}
        <div className="sc-topology-bar">
          <button type="button" disabled={busy || !review && !Array.isArray(updates)} aria-expanded={review}
            onClick={()=>show(!review)}>{review?'收起影响分析':'分析接线影响'}</button>
          {readImpact && !impact.value && !impact.error && <span role="status">正在核对全部画面…</span>}
        </div>
        {impact.error && <p role="alert">{impact.error}</p>}
        {impact.value && <PortImpactList report={impact.value}/>}
      </>}
      {error && <p role="alert">{error}</p>}
    </div>
  </EditorDialog>;
}

export function TopologyDialog({scene,page,client,rowVersion,onClose,onExpired}) {
  const load = useMemo(() => signal => resolveComposition(rootDoc(scene,page,rowVersion),client,{signal,partial:true}),
    [scene,page,rowVersion,client]);
  const {value:graph,error} = usePreview(load,onExpired);
  const [view,setView] = useState(scene.screenId), [active,select] = useState('');
  const [simulation,setSimulation] = useState(new Map());
  const [tab,setTab] = useState('test');
  const report = useMemo(() => graph && analyzeTopology(graph.documents,{simulation}),[graph,simulation]);
  const target = graph?.documents.find(d => d.scene.screenId === view)?.scene;
  const element = target?.elements.find(e => e.id === active);
  const local = simulation.get(view);
  const controls = target?.elements.filter(e => e.electrical?.role === 'source' || switchKinds.includes(e.kind));
  function simulate(id,value) {
    setSimulation(new Map(simulation).set(view,new Map(local).set(id,value)));
    select(id);
  }
  return <EditorDialog title="电气拓扑分析" description="仅在本地试算，模拟状态不会写入草稿或下发设备。推算结果不能代替现场验电。"
    onClose={onClose} action="结束试算" onSubmit={onClose}>
    {!target ? <p role={error ? 'alert':'status'}>{error || '正在读取接线关系…'}</p> : <div className="sc-topology-dialog">
      <div className="sc-topology-bar">
        <select aria-label="分析画面" value={view} onChange={e => {setView(e.target.value);select('');}}>
          {graph.documents.map(({scene:s}) => <option key={s.screenId} value={s.screenId}>{s.name}</option>)}
        </select>
        <EnergyLegend report={report}/>
        <span>{graph.documents.length} 张图 · {report.islands} 个无源网络</span>
        <button type="button" onClick={() => setSimulation(new Map())}>清空试算</button>
      </div>
      {!!graph.issues.size && <p role="alert">{[...graph.issues.values()].join('、')}，相关端口按未知处理。</p>}
      <div className="sc-topology-grid">
        <div>
          <div className="sc-topology-canvas"><SceneSvg scene={target} panels={{topology:report,simulating:true}}
            selection={active ? [active] : []} hideNavigation isElementInteractive={e => report.screens.get(view).has(e.id)}
            onElementActivate={(_,e) => select(e.id)}/></div>
          <div className="sc-topology-info">
            {element ? <><strong>{label(element)}</strong><EnergyDetail scene={target} element={element} report={report}/></> :
              <span>单击接线、母线或设备查看各端子状态及供电来源。</span>}
          </div>
        </div>
        <div className="sc-topology-side">
          <div className="sc-topology-tabs">
            <button type="button" aria-pressed={tab === 'test'} onClick={() => setTab('test')}>电源与开关</button>
            <button type="button" aria-pressed={tab === 'issues'} onClick={() => setTab('issues')}>诊断 · {report.issues.length}</button>
          </div>
          {tab === 'test' ? <>
            {!controls.some(e => e.electrical?.role === 'source') && <p>本图未设置电源。可在母线、分支节点或电源的“电气属性”中配置。</p>}
            {controls.map(e => {
              const source = e.electrical?.role === 'source';
              return <label className="sc-topology-control" key={e.id}>
                <span title={label(e)}>{label(e)}</span>
                <select aria-label={'试算 '+label(e)} value={local?.get(e.id) || 'unknown'} onChange={event => simulate(e.id,event.target.value)}>
                  <option value="unknown">未知</option><option value="on">{source?'供电':'合位'}</option>
                  <option value="off">{source?'无供电':'分位'}</option>
                </select>
              </label>;
            })}
          </> : <>
            {!report.issues.length && <p>当前模型未发现接线问题。</p>}
            {report.issues.map((row,i) => <button className="sc-topology-issue" key={i} type="button"
              onClick={() => {setView(row.screenId);select(row.elementId);}}>
              <strong>{row.screenId} · {row.elementId}</strong>{row.message}</button>)}
          </>}
        </div>
      </div>
    </div>}
  </EditorDialog>;
}
