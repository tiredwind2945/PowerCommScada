import React, {useEffect,useMemo,useRef,useState} from 'react';
import {subscribeAuthorityInvalidation} from '../../shared/lifecycle/authority-events.mjs';
import {readPendingEquipmentOperation} from '../equipment/pending.mjs';
import {createEquipment} from '../equipment/model.mjs';
import {primaryKinds,pinCount} from '../equipment/primary-wiring.mjs';
import {planPrimarySync,readSyncSources,commitPrimarySync} from './primary-sync.mjs';
import {StationDialog} from './StationDialog.jsx';
import {EditorDialog} from './ComponentPanels.jsx';
import {SceneSvg} from './SceneSvg.jsx';
import './primary-wiring.css';
import './primary-sync.css';

const emptyOptions = () => ({equipment:new Map(),newEquipment:new Map(),nodes:new Map(),direct:new Map(),resolutions:new Map(),idCache:new Map()});
const reference = e => e.text || (e.kind==='junction'?'连接点':e.kind==='busbar'?'母线':primaryKinds[e.kind])+
  ' ('+Math.round(e.x)+', '+Math.round(e.y)+')';
const symbol = e => !e.primaryRef && !e.componentRef && !e.modelRef && !e.panel && !e.bindingSlot;
const title = d => [d.code,d.name].filter(Boolean).join(' · ');
const voltage = e => e.target.value ? Number(e.target.value) : '';
const optionNames = {keep:'保留局部图',model:'采用模型',drawing:'采用画面'};
const entryName = (row,key) => row.drawing==='未上图' && key==='drawing' ? '移出接线模型' :
  row.status==='缺少引线' && key==='drawing' ? '断开模型端子' : optionNames[key];

function Rows({items,render}) {
  const [page,setPage] = useState(0), count = Math.ceil(items.length/15), at = Math.min(page,Math.max(0,count-1));
  return <>
    {items.slice(at*15,at*15+15).map(render)}
    {count>1 && <div className="sc-primary-actions sc-sync-pages">
      <button type="button" disabled={!at} onClick={() => setPage(at-1)}>上页</button>
      <span>{at+1} / {count}</span>
      <button type="button" disabled={at+1===count} onClick={() => setPage(at+1)}>下页</button>
    </div>}
  </>;
}

function Assignments({scene,directory,stationId,plan,options,patch,focus}) {
  const inventory = directory.equipment.filter(d => d.stationId===stationId);
  const allowed = new Set(inventory.map(d => d.equipmentId));
  const equipment = scene.elements.filter(e => symbol(e) && pinCount(e.kind) && (!e.equipmentId || allowed.has(e.equipmentId)));
  const nodes = scene.elements.filter(e => symbol(e) && ['junction','busbar'].includes(e.kind) && !e.equipmentId);
  const existing = directory.primaryWiring?.nodes.filter(n => n.stationId===stationId) || [];
  const extracted = new Map(plan.reverse.nodes.map(n => [n.elementId,n.nodeId]));
  const byId = new Map(plan.reverse.wiring.nodes.map(n => [n.nodeId,n]));
  const locate = (id,name) => <button type="button" className="sc-sync-locate" onClick={() => focus(id)} title={id}>{name}</button>;
  return <div className="sc-primary-scroll sc-sync-mapping">
    {!!equipment.length && <>
      <h4>设备关联 · {equipment.length}</h4>
      <Rows items={equipment} render={e => {
        const created = options.newEquipment.get(e.id);
        return <div className="sc-sync-pair" key={e.id}>
        {locate(e.id,reference(e))}
        <div>
          <select aria-label={'关联设备 '+e.id} value={created ? '+' : options.equipment.get(e.id) ?? e.equipmentId ?? ''}
            onFocus={() => focus(e.id)} onChange={event => event.target.value==='+' ?
              patch('newEquipment',e.id,{...createEquipment(stationId),name:e.text?.trim() || primaryKinds[e.kind],category:e.kind}) :
              patch('equipment',e.id,event.target.value)}>
            <option value="">不纳入</option>
            {!e.equipmentId && <option value="+">新建目录设备（待组态）</option>}
            {inventory.map(d => <option key={d.equipmentId} value={d.equipmentId}>{title(d)}</option>)}
          </select>
          {created && <div className="sc-sync-fields">
            <input aria-label={'新设备名称 '+e.id} placeholder="设备名称" value={created.name} maxLength={128}
              onChange={ev => patch('newEquipment',e.id,{...created,name:ev.target.value})}/>
            <input aria-label={'新设备编码 '+e.id} placeholder="设备编码" value={created.code} maxLength={128}
              onChange={ev => patch('newEquipment',e.id,{...created,code:ev.target.value})}/>
          </div>}
        </div>
      </div>;}}/>
    </>}
    {!!plan.direct.candidates.length && <>
      <h4>设备直连 · 拆分为两条引线</h4>
      <Rows items={plan.direct.candidates} render={({elementId:id,title:name},i) => {
        const value = options.direct.get(id);
        return <div className="sc-sync-pair" key={id}>
          <label><input type="checkbox" aria-label={'拆分直连线 '+id} checked={!!value}
            onChange={e => {focus(id);patch('direct',id,e.target.checked ? {name:'连接点 '+(i+1),voltageV:''} : undefined);}}/>
            {name}</label>
          {value && <div className="sc-sync-fields">
            <input aria-label={'直连节点名称 '+id} value={value.name} maxLength={128}
              onChange={e => patch('direct',id,{...value,name:e.target.value})}/>
            <input aria-label={'直连节点电压 '+id} type="number" placeholder="电压 V" min="1" max="2000000"
              value={value.voltageV} onChange={e => patch('direct',id,{...value,voltageV:voltage(e)})}/> V
          </div>}
        </div>;
      }}/>
    </>}
    {!!nodes.length && <>
      <h4>连接节点 · {nodes.length}</h4>
      <Rows items={nodes} render={e => {
        const value = options.nodes.get(e.id) || {};
        const current = byId.get(extracted.get(e.id)), linked = !!current || options.nodes.has(e.id);
        return <div className="sc-sync-pair" key={e.id}>
          {locate(e.id,reference(e))}
          <div>
            <select aria-label={'映射节点 '+e.id} onFocus={() => focus(e.id)}
              value={value.nodeId || (linked ? '+' : '')}
              onChange={ev => patch('nodes',e.id,ev.target.value ? ev.target.value==='+' ? {} : {nodeId:ev.target.value} : undefined)}>
              <option value="">仅随引线识别</option>
              <option value="+">新建同类型节点</option>
              {existing.map(n => <option key={n.nodeId} value={n.nodeId}>{n.name} · {n.voltageV} V</option>)}
            </select>
            {linked && <div className="sc-sync-fields">
              <input aria-label={'反向节点名称 '+e.id} value={value.name ?? current?.name ?? ''} maxLength={128}
                disabled={!!value.nodeId} onChange={ev => patch('nodes',e.id,{...value,name:ev.target.value})}/>
              <input type="number" min="1" max="2000000" placeholder="电压 V" aria-label={'反向节点电压 '+e.id}
                value={e.electrical?.voltageV ?? value.voltageV ?? (current?.voltageV || '')} disabled={!!e.electrical}
                onChange={ev => patch('nodes',e.id,{...value,voltageV:voltage(ev)})}/> V
            </div>}
          </div>
        </div>;
      }}/>
    </>}
    {!nodes.length && !equipment.length && !plan.direct.candidates.length &&
      <p>本图没有需要关联的手工设备或节点，可直接核对接线差异。</p>}
  </div>;
}

function Differences({plan,options,modify,patch,focus,preview}) {
  const [conflictsOnly,setFilter] = useState(false);
  const rows = plan.rows.filter(r => r.conflict || !conflictsOnly || preview);
  return <>
    {!preview && <div className="sc-primary-actions sc-sync-switches">
      <label><input type="checkbox" checked={!!options.includeMissing}
        onChange={e => modify({includeMissing:e.target.checked,resolutions:new Map()})}/>补入未上图的设备、节点和引线</label>
      <label><input type="checkbox" checked={conflictsOnly} onChange={e => setFilter(e.target.checked)}/>只看冲突</label>
    </div>}
    <div className="sc-primary-scroll">
      {rows.length ? <table className="sc-sync-diff"><thead><tr>
        <th>对象 / 差异</th><th>已保存画面</th><th>编辑区</th><th>当前模型</th><th>{preview?'同步选择':'处理方式'}</th>
      </tr></thead><tbody>
        {rows.map(row => <tr key={row.key} data-conflict={!row.choice}>
          <td><button className="sc-sync-locate" type="button" title={row.key} disabled={!row.elementId}
            onClick={() => focus(row.elementId)}>{row.title}</button>
            <div className={row.conflict?'sc-primary-warning':'sc-sync-tag'}>{row.status}</div></td>
          <td title={row.ids?.before}>{row.before}</td><td title={row.ids?.drawing} data-use={row.choice==='drawing'}>{row.drawing}</td>
          <td title={row.ids?.remote} data-use={row.choice==='model'}>{row.remote}</td>
          <td>{preview || row.choices.length===1 ? entryName(row,row.choice) :
            <select aria-label={'处理 '+row.title} value={row.choice} onFocus={() => focus(row.elementId)}
              onChange={e => patch('resolutions',row.key,e.target.value)}>
              {row.conflict && <option value="">待选择</option>}
              {row.choices.map(key => <option key={key} value={key}>{entryName(row,key)}</option>)}
            </select>}</td>
        </tr>)}
      </tbody></table> : <p>{conflictsOnly && !preview ? '没有接线冲突。' :
        plan.sceneChanged ? '接线一致，仍有图元关联或标签变更，请查看同步预览。' : '已识别的接线没有差异。'}</p>}
      {preview && !!plan.changes.length && <><h4>画面变更 · {plan.changes.length}</h4>
        {plan.changes.map((c,i) => <button className="sc-primary-change" type="button" key={i}
          onClick={() => focus(c.elementId)}><strong data-warn={!!c.confirm}>{c.action}</strong>{c.detail}</button>)}</>}
      {preview && !!plan.reverse.adopted.length && <p>在原位置关联 {plan.reverse.adopted.length} 个图元，保留画面布局。</p>}
    </div>
  </>;
}

const stages = ['反向建模','接线差异','同步预览'];

export function PrimarySyncDialog({page,scene,stored,rowVersion,screens,client,context,layers,initialStation,onClose,onApply,onPending,stationTools}) {
  const [review,reviewStation]=useState(null);
  const [source,setSource] = useState(null), [stationId,select] = useState('');
  const [options,setOptions] = useState(emptyOptions), [selected,focus] = useState('');
  const [stage,show] = useState(0), [approved,confirm] = useState(null);
  const [error,fail] = useState(''), [busy,wait] = useState(false), [blocked,block] = useState(false);
  const [epoch,refresh] = useState(0), active = useRef(null), expired = useRef(null);
  expired.current = context.onSessionExpired;
  const saved = useMemo(() => stored ? JSON.parse(stored) : null,[stored]);
  const directory = source?.base.directory;
  const plan = useMemo(() => {
    if (!directory || !stationId) return null;
    try {
      const result = planPrimarySync(scene,saved,directory,stationId,options,layers);
      if (!result.ready && saved && source.page.revisionRowVersion!==page.revisionRowVersion &&
          !result.unresolved && !result.issues.some(i => i.blocking))
        return {...result,ready:true,refreshOnly:true};
      return result;
    }
    catch (e) {return {error:e.message};}
  },[directory,source,page,scene,saved,stationId,options,layers]);

  function reset(station) {
    select(station);setOptions(emptyOptions());focus('');confirm(null);
    show(scene.elements.some(e => symbol(e) && (pinCount(e.kind) || ['busbar','junction'].includes(e.kind))) ? 0 : 1);
  }
  useEffect(() => {
    const request = new AbortController(), {signal} = request;
    active.current = request;
    const reject = message => {
      active.current?.abort();setSource(null);fail(message);wait(false);
    };
    const timeout = setTimeout(() => reject('读取超时，请重新比对。'),15000);
    const off = subscribeAuthorityInvalidation(() => {block(true);reject('授权已变化，请关闭并重新读取工程。');});
    wait(true);fail('');setSource(null);
    readSyncSources(client,screens,scene,rowVersion,signal).then(result => {
      if (signal.aborted) return;
      const d = result.base.directory;
      const device = scene.elements.find(e => e.equipmentId && pinCount(e.kind));
      const node = scene.elements.find(e => e.primaryRef?.role==='node');
      const inferred = d.equipment.find(e => e.equipmentId===device?.equipmentId)?.stationId ||
        d.primaryWiring?.nodes.find(n => n.nodeId===node?.primaryRef.nodeId)?.stationId;
      const requested = epoch ? stationId : initialStation;
      reset(d.stations.some(s => s.stationId===requested) ? requested : inferred || d.stations[0]?.stationId || '');
      setSource(result);wait(false);
    }).catch(e => {
      if (signal.aborted) return;
      reject(e.message);
      if (e.status===401) expired.current?.();
    }).finally(() => {clearTimeout(timeout);if (active.current===request) active.current=null;});
    return () => {off();clearTimeout(timeout);request.abort();active.current?.abort();};
  },[client,screens,scene,rowVersion,epoch]);

  function modify(changes) {
    confirm(null);
    setOptions({...options,...changes});
  }
  function patch(name,id,value) {
    const map = new Map(options[name]);
    if (value===undefined) map.delete(id);else map.set(id,value);
    const resets = {};
    if (name==='equipment') {
      resets.newEquipment = new Map(options.newEquipment);
      resets.newEquipment.delete(id);
      resets.direct = new Map();
    }
    modify({[name]:map,...(name==='resolutions' ? {} : {resolutions:new Map()}),...resets});
  }
  async function submit() {
    if (busy || blocked || !plan || plan.error || error || active.current) return;
    if (stage<2) {if (!stage || plan.ready) show(stage+1);return;}
    if (approved!==plan || !plan.ready) return;
    const controller = active.current = new AbortController();
    const timer = setTimeout(() => controller.abort(),30000);
    const {signal} = controller;
    wait(true);
    try {
      const latest = await commitPrimarySync({client,screens,scene,rowVersion,context,source,plan,signal,onPending});
      signal.throwIfAborted();
      onApply(plan,latest);
    } catch (e) {
      const pending = readPendingEquipmentOperation(context);
      if (pending) {
        onPending(pending);block(true);setSource(null);
        fail('设备目录保存结果待核验，请关闭窗口后核查原设备操作。');
      } else if ([401,403].includes(e.status)) {
        block(true);setSource(null);fail('授权已变化，请关闭并重新读取工程。');
        if (e.status===401) expired.current?.();
      } else fail(signal.aborted ? '操作已中断，请重新比对。' : e.message);
      confirm(null);
    } finally {clearTimeout(timer);active.current=null;wait(false);}
  }
  const preview = stage===2;
  const disabled = busy || blocked || error || !plan || plan.error || stage>0 && !plan.ready || preview && approved!==plan;
  const action = busy ? '请稍候…' : !stage ? '核对接线差异' : !preview ? '预览同步结果' :
    plan?.refreshOnly ? '采用最新工程版本' :
      plan?.modelChanged ? (plan.sceneChanged ? '保存模型并应用到编辑区' : '保存接线模型') : '应用到编辑区';
  const output = preview && plan?.ready ? plan.scene : scene;
  const conflicts = plan?.rows?.filter(r => r.conflict).length;
  const warnings = plan?.issues?.filter(i => i.blocking).length;
  if (review && !blocked) return <StationDialog {...stationTools} request={review} onClose={()=>reviewStation(null)}/>;
  return <EditorDialog title="图模双向同步" description="对照已保存画面、当前编辑区和最新设备目录。画面变更应用后仍需保存草稿。"
    onClose={() => {if (!busy || !source) onClose();}} onSubmit={submit} disabled={!!disabled} action={action}>
    <div className="sc-primary-wiring">
      {error && <div role="alert" className="sc-primary-actions">{error}
        {!blocked && <button type="button" onClick={() => refresh(v => v+1)}>重新比对</button>}</div>}
      {!directory ? busy && <p role="status">正在核对画面和接线模型版本…</p> : !stationId ?
        <p>工程没有站点，请先在设备目录建站。</p> :
        <fieldset disabled={busy || !!error} className="sc-primary-content">
          <div className="sc-primary-actions">
            <label>站点<select aria-label="图模同步站点" value={stationId} onChange={e => reset(e.target.value)}>
              {directory.stations.map(s => <option key={s.stationId} value={s.stationId}>{s.name}</option>)}
            </select></label>
            {stages.map((name,i) => <button key={name} type="button" aria-pressed={stage===i} disabled={i===2 && !plan?.ready}
              onClick={() => {confirm(null);show(i);}}>{name}</button>)}
            {preview && plan?.ready && stationTools && !plan.refreshOnly && <button type="button" disabled={rowVersion==='0'}
              onClick={()=>reviewStation({base:source.base,kind:'merge',stationId,merged:plan.scene,
                candidate:plan.modelChanged ? {...directory,primaryWiring:plan.wiring,equipment:[...directory.equipment,...plan.additions]} : directory})}>
              全站联合预览</button>}
            <span>画面版本 {rowVersion}　目录版本 {source.base.rowVersion}</span>
          </div>
          {source.page.revisionRowVersion!==page.revisionRowVersion &&
            <div className="sc-primary-warning">工程修订已更新，当前画面版本未变。本次使用最新目录比对。</div>}
          {plan?.error ? <p role="alert">{plan.error}</p> : plan && <div className="sc-sync-view">
            <div className="sc-primary-canvas">
              <div className="sc-primary-actions">
                <strong>{preview?'同步后':'当前编辑区'}</strong>
                <span>识别 {plan.reverse.devices.length} 台设备 · {plan.reverse.nodes.length} 个节点</span>
              </div>
              <div className="sc-primary-paper"><SceneSvg scene={output} hideNavigation
                selection={selected && output.elements.some(e => e.id===selected) ? [selected] : []}/></div>
              {!!plan.issues.length && <div className="sc-sync-issues" role={warnings?'alert':'status'}>
                {plan.issues.map((issue,i) => <button type="button" key={i} className="sc-primary-change"
                  onClick={() => focus(issue.elementId)}><strong data-warn={!!issue.blocking}>{issue.blocking?'需处理':'提示'}</strong>
                  {issue.message}</button>)}
              </div>}
            </div>
            <section className="sc-primary-column">
              <header><strong>{!stage?'设备与连接节点':'接线差异 · '+plan.rows.length+' 项'}</strong>
                <span>{warnings ? warnings+' 项需处理　' : ''}{conflicts} 项冲突 · {plan.unresolved} 项待选择</span></header>
              {!!plan.additions.length && <div className="sc-primary-warning">将新建 {plan.additions.length} 台待组态目录设备，不自动绑定点位。</div>}
              {preview && !!plan.additions.length && <div className="sc-sync-additions">
                {plan.additions.map(d => <div key={d.equipmentId}>{title(d)} · {primaryKinds[d.category]}</div>)}
              </div>}
              {!stage ? <Assignments {...{scene,directory,stationId,plan,options,patch,focus}}/> :
                <Differences {...{plan,options,modify,patch,focus,preview}}/>}
              {preview && <label><input type="checkbox" aria-label="确认同步结果" checked={approved===plan}
                onChange={e => confirm(e.target.checked ? plan : null)}/>
                {plan.refreshOnly ? '仅更新编辑区的工程版本，不改接线和画面' :
                  plan.modelChanged ? '确认写入设备目录草稿，画面撤销不会回退目录' : '已核对画面变更，设备目录保持不变'}</label>}
              {stage===1 && !plan.ready && !plan.unresolved && !warnings && <div role="status">按当前选择无需同步。</div>}
            </section>
          </div>}
        </fieldset>}
    </div>
  </EditorDialog>;
}
