import React, {useEffect,useMemo,useRef,useState} from 'react';
import {subscribeAuthorityInvalidation} from '../../shared/lifecycle/authority-events.mjs';
import {newStableId} from '../equipment/model.mjs';
import {primaryKinds,makePrimaryDevice,emptyWiring,stationWiring,primaryWiringErrors} from '../equipment/primary-wiring.mjs';
import {readPendingEquipmentOperation} from '../equipment/pending.mjs';
import {assertPrimaryVersion,savePrimaryDraft} from './primary-draft.mjs';
import {planPrimaryUpdate} from './primary-update.mjs';
import {semanticEqual} from './common-selection-value.mjs';
import {SchemeManagerDialog} from './SchemeManagerDialog.jsx';
import {StandardSchemeDialog} from './StandardSchemeDialog.jsx';
import {StationDialog} from './StationDialog.jsx';
import {EditorDialog} from './ComponentPanels.jsx';
import {voltageLabel} from './electrical-model.mjs';
import {SceneSvg} from './SceneSvg.jsx';
import './primary-wiring.css';

const options = Object.entries(primaryKinds).map(([id,label]) => <option key={id} value={id}>{label}</option>);
const title = d => [d.code,d.name].filter(Boolean).join(' · ');
const remove = (array,row) => array.filter(v => v !== row);
const replace = (array,row,next) => array.map(v => v === row ? next : v);

function Nodes({stationId,station,wiring,update}) {
  const [voltage,setVoltage] = useState(10000);
  const count = new Map();
  for (const d of station.devices) for (const t of d.terminals)
    if (t.nodeId) count.set(t.nodeId,(count.get(t.nodeId)||0)+1);
  function add(kind) {
    const node = {kind,nodeId:newStableId('node'),stationId,voltageV:voltage,
      name:(kind === 'busbar' ? '母线 ' : '连接点 ')+(station.nodes.filter(n => n.kind === kind).length+1)};
    update({nodes:[...wiring.nodes,node]});
  }
  const edit = (n,fields) => update({nodes:replace(wiring.nodes,n,{...n,...fields})});
  return <section className="sc-primary-column">
    <header><strong>母线与连接节点</strong><span>{station.nodes.length} 个节点</span></header>
    <div className="sc-primary-actions">
      <label>电压 V<input type="number" min="1" max="2000000" aria-label="新增节点电压" value={voltage} onChange={e => setVoltage(e.target.value ? Number(e.target.value) : '')}/></label>
      <button type="button" disabled={!voltage || wiring.nodes.length>=512} onClick={() => add('busbar')}>新增母线</button>
      <button type="button" disabled={!voltage || wiring.nodes.length>=512} onClick={() => add('junction')}>新增连接点</button>
    </div>
    <div className="sc-primary-scroll">
      <table><thead><tr><th>节点名称</th><th>类型</th><th>电压 V</th><th>接入</th><th></th></tr></thead>
        <tbody>{station.nodes.map((n,i) => {
          const number = count.get(n.nodeId) || 0;
          return <tr key={n.nodeId}>
            <td title={n.nodeId}><input aria-label={'节点名称 '+(i+1)} value={n.name} maxLength={128} onChange={e => edit(n,{name:e.target.value})}/></td>
            <td><select aria-label={'节点类型 '+(i+1)} value={n.kind} onChange={e => edit(n,{kind:e.target.value})}>
              <option value="busbar">母线</option><option value="junction">连接点</option></select></td>
            <td><input type="number" min="1" max="2000000" aria-label={'节点电压 '+(i+1)} value={n.voltageV}
              onChange={e => edit(n,{voltageV:e.target.value ? Number(e.target.value) : ''})}/></td>
            <td>{number}</td>
            <td><button type="button" title={number ? '请先移走接入该节点的端子' : '删除节点'} disabled={number>0}
              aria-label={'删除节点 '+n.name} onClick={() => update({nodes:remove(wiring.nodes,n)})}>删除</button></td>
          </tr>;
        })}</tbody>
      </table>
      {!station.nodes.length && <p>先添加母线或连接点，再为设备端子选择接入位置。</p>}
    </div>
  </section>;
}

function Devices({stationId,directory,station,wiring,update}) {
  const [search,filter] = useState('');
  const [page,go] = useState(0);
  const byId = new Map(station.devices.map(d => [d.equipmentId,d]));
  const candidates = directory.equipment.filter(e => e.stationId === stationId &&
    (title(e)+' '+e.equipmentId).toLowerCase().includes(search.trim().toLowerCase()));
  const automatic = candidates.filter(e => !byId.has(e.equipmentId) && Object.hasOwn(primaryKinds,e.category));
  const pages = Math.max(1,Math.ceil(candidates.length/20)), offset = Math.min(page,pages-1)*20;
  const addKnown = () => update({devices:[...wiring.devices,...automatic.map(e => makePrimaryDevice(e.equipmentId,e.category))]});
  const choices = station.nodes.map((n,i) => <option value={n.nodeId} key={n.nodeId}>{i+1} · {n.name} / {voltageLabel(n.voltageV)}</option>);
  function choose(eq,kind) {
    const prior = byId.get(eq.equipmentId);
    if (!kind) return update({devices:remove(wiring.devices,prior)});
    const device = makePrimaryDevice(eq.equipmentId,kind,prior);
    update({devices:prior ? replace(wiring.devices,prior,device) : [...wiring.devices,device]});
  }
  function patch(d,t,attrs) {
    update({devices:replace(wiring.devices,d,{...d,terminals:replace(d.terminals,t,{...t,...attrs})})});
  }
  return <section className="sc-primary-column">
    <header><strong>设备端子</strong><span>已建模 {station.devices.length} 台</span></header>
    <div className="sc-primary-actions">
      <input aria-label="筛选一次设备" type="search" placeholder="设备名称或编号" value={search} onChange={e => {filter(e.target.value);go(0);}}/>
      <button type="button" disabled={!automatic.length || automatic.length+wiring.devices.length>512}
        title="只添加筛选结果中类别与一次类型完全匹配的设备，不推测端子接线" onClick={addKnown}>按类别添加 {automatic.length} 台</button>
      {pages>1 && <>
        <button type="button" disabled={!offset} onClick={() => go(page-1)}>上页</button>
        <span>{page+1}/{pages}</span>
        <button type="button" disabled={page+1>=pages} onClick={() => go(page+1)}>下页</button>
      </>}
    </div>
    <div className="sc-primary-scroll">
      <table><thead><tr><th>目录设备</th><th>一次类型</th><th>编号与端子名称</th><th>接入节点</th></tr></thead>
        <tbody>{candidates.slice(offset,offset+20).map(eq => {
          const id = eq.equipmentId, d = byId.get(id);
          return (d?.terminals || [null]).map((t,i) => {
            const key = id+' T'+t?.number;
            return <tr key={key}>
              {i === 0 && <>
                <td rowSpan={d?.terminals.length || 1} title={id}>{title(eq)}</td>
                <td rowSpan={d?.terminals.length || 1}>
                  <select aria-label={'设备类型 '+id} value={d?.kind || ''} disabled={!d && wiring.devices.length>=512}
                    onChange={e => choose(eq,e.target.value)}>
                    <option value="">{d?'移出接线模型':'未建模'}</option>{options}
                  </select>
                </td>
              </>}
              {t ? <>
                <td><label title={t.terminalId}>T{t.number}
                  <input aria-label={'端子名称 '+key} maxLength={128} value={t.name} onChange={e => patch(d,t,{name:e.target.value})}/>
                </label></td>
                <td><select aria-label={'接入节点 '+key} value={t.nodeId} onChange={e => patch(d,t,{nodeId:e.target.value})}>
                  <option value="">未接线</option>{choices}
                </select></td>
              </> : <td colSpan="2">选择一次类型后配置端子</td>}
            </tr>;
          });
        })}</tbody>
      </table>
      {!candidates.length && <p>没有匹配的设备，请核对筛选条件或站点设备目录。</p>}
    </div>
  </section>;
}

function Preview({plan,confirmed,confirm}) {
  const [selected,setSelected] = useState('');
  const [zoom,setZoom] = useState(1);
  return <div className="sc-primary-result">
    <div className="sc-primary-canvas">
      <div className="sc-primary-actions">
        <span>{plan.nodeCount} 个节点 · {plan.deviceCount} 台设备 · {plan.connected} / {plan.terminalCount} 端子已接线</span>
        <select aria-label="单线图预览缩放" value={zoom} onChange={e => setZoom(Number(e.target.value))}>
          <option value="1">适应窗口</option><option value="1.5">150%</option><option value="2">200%</option><option value="3">300%</option>
        </select>
      </div>
      <div className="sc-primary-paper">
        <div style={{width:zoom*100+'%',height:zoom*100+'%'}}>
          <SceneSvg scene={plan.scene} selection={selected?[selected]:[]} hideNavigation/>
        </div>
      </div>
    </div>
    <section className="sc-primary-column">
      <header><strong>接线增量更新 · {plan.changes.length} 项</strong><span>保留 {plan.unchanged} 条引线</span></header>
      <div className="sc-primary-scroll">
        {plan.issues.map((text,i) => <p className="sc-primary-warning" key={i}>{text}</p>)}
        {!plan.changes.length && <p>本图与所选站点的接线模型一致。</p>}
        {plan.changes.map((c,i) => <button type="button" className="sc-primary-change" key={i}
          disabled={!plan.scene.elements.some(e => e.id === c.elementId)}
          aria-pressed={selected === c.elementId} onClick={() => setSelected(c.elementId)}>
          <strong data-warn={!!c.confirm}>{c.action}</strong><span>{c.detail}</span>
        </button>)}
      </div>
      {plan.requiresReview && <label><input type="checkbox" aria-label="确认接线变更" checked={confirmed}
        onChange={e => confirm(e.target.checked)}/>已核对改接、换型和移除等变更</label>}
    </section>
  </div>;
}

export function PrimaryWiringDialog({page,context,scene,client,layers,onClose,onSaved,onApply,onPending,onSync,stationTools}) {
  const [schemes,manageSchemes]=useState(false);
  const [review,reviewStation]=useState(null),[standard,openStandard]=useState(false);
  const [base,setBase] = useState(), [directory,setDirectory] = useState();
  const [stationId,select] = useState(''), [preview,show] = useState(false);
  const [busy,setBusy] = useState(false), [message,setMessage] = useState(''), [invalid,fail] = useState('');
  const [confirmation,setConfirmation] = useState(null);
  const [orphans,cleanOrphans] = useState(false);
  const [leaving,setLeaving] = useState(false);
  const active = useRef(null), originalPage = useRef(page);
  const expire = useRef(context.onSessionExpired);
  expire.current = context.onSessionExpired;
  useEffect(() => {
    const controller = new AbortController(), {signal} = controller;
    const reject = reason => {
      controller.abort();active.current?.abort();setBase(null);setDirectory(null);fail(reason);
    };
    const timeout = setTimeout(() => reject('读取一次接线模型超时。'),15000);
    const off = subscribeAuthorityInvalidation(() => reject('授权已变化，请重新读取工程。'));
    client.draft(signal).then(data => {
      if (signal.aborted) return;
      assertPrimaryVersion(data,originalPage.current);
      setBase(data);setDirectory(data.directory);
      const device = scene.elements.find(e => e.primaryRef && e.equipmentId);
      const node = scene.elements.find(e => e.primaryRef?.role === 'node');
      select(data.directory.equipment.find(d => d.equipmentId === device?.equipmentId)?.stationId ||
        data.directory.primaryWiring?.nodes.find(n => n.nodeId === node?.primaryRef.nodeId)?.stationId ||
        data.directory.stations[0]?.stationId || '');
    }).catch(e => {
      if (signal.aborted) return;
      reject(e.message);
      if (e.status === 401) expire.current?.();
    }).finally(() => clearTimeout(timeout));
    return () => {off();clearTimeout(timeout);controller.abort();active.current?.abort();};
  },[client,scene]);

  const wiring = directory?.primaryWiring || emptyWiring();
  const station = directory && stationWiring(directory,stationId);
  const dirty = !!base && !semanticEqual(base.directory.primaryWiring || emptyWiring(),wiring);
  const errors = directory ? primaryWiringErrors(directory) : [];
  function update(fields) {
    setDirectory({...directory,primaryWiring:{...wiring,...fields}});
    setMessage('');setConfirmation(null);setLeaving(false);cleanOrphans(false);
  }
  const plan = useMemo(() => {
    if (!preview || !directory || !stationId) return null;
    try {return planPrimaryUpdate(scene,directory,stationId,layers,orphans);}
    catch (e) {return {error:e.message};}
  },[preview,directory,stationId,layers,scene,orphans]);
  const saving = dirty && !preview;
  const canApply = preview && !dirty && plan?.changes?.length && (!plan.requiresReview || confirmation === plan);
  const action = busy ? '请稍候…' : saving ? '保存接线模型' : preview ? '应用到编辑区' : '预览接线';
  function close() {
    if (busy && !invalid) return;
    if (dirty && !invalid) return setLeaving(true);
    onClose();
  }
  async function submit() {
    if (!base || invalid || active.current || errors.length || !stationId) return;
    if (!saving && !preview) return show(true);
    if (!saving && !canApply) return;
    const request = active.current = new AbortController();
    const timer = setTimeout(() => request.abort(),30000);
    const {signal} = request;
    setBusy(true);setMessage('');
    try {
      assertPrimaryVersion(base,page);
      if (saving) {
        const next = await savePrimaryDraft(client,context,base,wiring,signal,onPending);
        signal.throwIfAborted();
        setBase(next);setDirectory(next.directory);setConfirmation(null);
        onSaved(next);show(true);
        setMessage('一次接线模型已保存到工程草稿。画面尚未更新。');
      } else {
        const latest = assertPrimaryVersion(await client.draft(signal),page);
        signal.throwIfAborted();
        if (latest.rowVersion !== base.rowVersion || !semanticEqual(latest.directory,base.directory))
          throw new Error('设备或接线模型版本已变化，请重新读取画面。');
        onApply(plan.scene);
      }
    } catch (e) {
      const pending = readPendingEquipmentOperation(context);
      if (pending) {
        onPending(pending);
        fail('设备目录保存结果待核验，请关闭窗口后核查原设备操作。');
      } else if ([401,403,409].includes(e.status) || !saving) {
        fail(signal.aborted ? '读取超时或授权已变化，请重新打开。' : e.message);
      } else setMessage(e.message);
      if (e.status === 401) expire.current?.();
    } finally {
      clearTimeout(timer);active.current=null;setBusy(false);
    }
  }
  const props = {directory,wiring,stationId,station,update};
  if (schemes && !invalid && base) return <SchemeManagerDialog {...{base,stationId,stationTools,scene,client,context,page,layers,onApply}}
    onClose={()=>manageSchemes(false)}/>;
  if (standard && !invalid && base) return <StandardSchemeDialog {...{base,stationId,stationTools,scene,client,context,page,layers,onApply}}
    onClose={()=>openStandard(false)}/>;
  if (review && !invalid) return <StationDialog {...stationTools} request={review} onClose={()=>reviewStation(null)}/>;
  return <EditorDialog title="一次接线模型" description="模型保存在工程设备目录。仅排版时可撤销，补建接线或更新方案需核对后联合保存。"
    onClose={close} onSubmit={submit} action={action}
    disabled={!!invalid || busy || !stationId || !!errors.length || leaving || (preview && !canApply)}>
    <div className="sc-primary-wiring">
      {invalid ? <p role="alert">{invalid}</p> : !directory ? <p role="status">正在读取设备目录…</p> :
        !stationId ? <p>工程中还没有站点，请先在设备目录中建立站点和设备。</p> :
        <fieldset disabled={busy} className="sc-primary-content">
          <div className="sc-primary-actions">
            <label>站点<select aria-label="一次接线站点" value={stationId} disabled={dirty} title={dirty ? "请先保存模型或放弃变更" : ""}
              onChange={e => {select(e.target.value);setMessage('');setConfirmation(null);cleanOrphans(false);}}>
              {directory.stations.map(s => <option value={s.stationId} key={s.stationId}>{s.name}</option>)}
            </select></label>
            <button type="button" aria-pressed={!preview} onClick={() => show(false)}>编辑模型</button>
            <button type="button" aria-pressed={preview} disabled={!!errors.length} onClick={() => show(true)}>单线图预览</button>
            <button type="button" disabled={dirty || !!errors.length} title={dirty?'请先保存模型或放弃变更':'10 kV 单母线、单母线分段和整间隔扩建'}
              onClick={()=>openStandard(true)}>按标准方案成图</button>
            <button type="button" disabled={dirty || !!errors.length} title={dirty?'请先保存模型或放弃变更':'方案实例、间隔升级及复杂接线自动成图'}
              onClick={()=>manageSchemes(true)}>方案版本与复杂接线</button>
            <button type="button" disabled={dirty} title={dirty?'请先保存模型或放弃变更':'反向建模与接线差异比对'} onClick={() => onSync(stationId)}>图模同步</button>
            {stationTools && <button type="button" disabled={!!errors.length || stationTools.rowVersion==='0'}
              title="预览全站影响，可同时保存模型和已有画面"
              onClick={()=>reviewStation({base,stationId,candidate:directory,kind:'model'})}>全站联合预览</button>}
            <span>{dirty ? '模型有未保存变更' : '目录版本 '+base.rowVersion}</span>
          </div>
          {leaving && <div className="sc-primary-actions" role="alert">放弃尚未保存的接线模型变更？
            <button type="button" onClick={() => setLeaving(false)}>继续编辑</button>
            <button type="button" onClick={onClose}>放弃并关闭</button>
          </div>}
          {!!errors.length && <div role="alert">{errors.slice(0,2).join('　')}{errors.length>2 && ' 等 '+errors.length+' 个问题'}</div>}
          {message && <div role="status">{message}</div>}
          {preview && (!!plan?.unresolved || orphans) && <label>
            <input type="checkbox" checked={orphans} onChange={e => {cleanOrphans(e.target.checked);setConfirmation(null);}}/>
            同时处理无法归站的失效图元
          </label>}
          {preview && dirty && <div className="sc-primary-warning">当前为未保存的模型预览，请回到“编辑模型”保存后应用。</div>}
          {preview ? plan?.error ? <p role="alert">{plan.error}</p> : plan &&
            <Preview plan={plan} confirmed={confirmation === plan} confirm={ok => setConfirmation(ok?plan:null)}/> :
            <div className="sc-primary-tables">
              <Nodes key={'n'+stationId} {...props}/>
              <Devices key={'d'+stationId} {...props}/>
            </div>}
        </fieldset>}
    </div>
  </EditorDialog>;
}
