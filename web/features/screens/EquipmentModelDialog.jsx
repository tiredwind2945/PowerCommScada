import React, {useEffect, useMemo, useRef, useState} from 'react';
import {subscribeAuthorityInvalidation} from '../../shared/lifecycle/authority-events.mjs';
import {EditorDialog} from './ComponentPanels.jsx';
import {SceneSvg} from './SceneSvg.jsx';
import {loadModelPoints, auditEquipment} from './equipment-audit.mjs';
import {equipmentLocations, linkDrawing, planDrawing, previewDrawing} from './equipment-drawing.mjs';
import {elementReferences} from './collector.mjs';
import {semanticEqual} from './common-selection-value.mjs';
import './equipment-model.css';

const levels = {error:'错误',warning:'注意',info:'提示'};
const mismatch = '工程草稿或设备目录版本已变，请重新读取画面后校验。';
const empty = new Map();
function checkVersion(page,body) {
  if (page.projectId !== body.projectId || page.revisionId !== body.revisionId ||
      page.revisionRowVersion !== body.revisionRowVersion) throw new Error(mismatch);
  return body;
}

function useDirectory(equipmentClient,page,onExpired) {
  const [state,set] = useState({});
  const controller = useRef();
  useEffect(() => {
    const request = controller.current = new AbortController();
    const fail = error => {request.abort();set({error});};
    const timer = setTimeout(() => fail('读取设备目录超时，请重新打开。'),15000);
    const off = subscribeAuthorityInvalidation(() => fail('授权已变化，请重新读取画面。'));
    equipmentClient.draft(request.signal).then(result => {
      if (!request.signal.aborted) set({body:checkVersion(page,result)});
    }).catch(e => {
      if (request.signal.aborted) return;
      fail(e.message);
      if (e.status === 401) onExpired?.();
    }).finally(() => clearTimeout(timer));
    return () => {clearTimeout(timer);request.abort();off();};
  },[equipmentClient,page,onExpired]);
  return {...state,signal:controller.current?.signal};
}

function usePoints(client,page,scene,devices,signal,onExpired) {
  const [state,set] = useState({});
  useEffect(() => {
    if (!signal || signal.aborted || !devices) return;
    const request = new AbortController();
    const abort = () => request.abort();
    signal.addEventListener('abort',abort);
    const timer = setTimeout(() => {
      abort();set({devices,error:'点目录查询超时，请缩小设备范围。'});
    },30000);
    const start = setTimeout(() => {
      loadModelPoints(client,page,scene,devices,request.signal).then(points => {
        if (!request.signal.aborted) set({devices,points});
      }).catch(e => {
        if (request.signal.aborted) return;
        set({devices,error:e.message});
        if (e.status === 401) onExpired?.();
      }).finally(() => clearTimeout(timer));
    },120);
    return () => {abort();clearTimeout(start);clearTimeout(timer);signal.removeEventListener('abort',abort);};
  },[client,page,scene,devices,signal,onExpired]);
  return state.devices === devices ? state : {};
}

// A single authorized snapshot drives diagnostics and the proposed delta.
// Changing the scope invalidates the previous preview and all confirmations.
function compare(scene,directory,selected,points,choices,layers,columns) {
  const {issues,slots} = auditEquipment(scene,directory,points,selected,choices);
  try {
    const changes = scene.collector ? [] : planDrawing(scene,directory,selected,slots,{layers,columns});
    for (const c of changes) {
      if (['新增','移除','解除关联'].includes(c.action) || c.manual) continue;
      issues.push({code:'drawingDelta',equipmentId:c.equipmentId,elementId:c.elementId,
        severity:c.confirm || c.blocked ? 'warning':'info',message:c.action+' · '+c.detail});
    }
    return {issues,changes};
  } catch (e) {
    return {issues,changes:[],error:e.message};
  }
}

const invalidReferences = new Set(['primaryMismatch','missingDevice','missingSlot','slotMismatch','foreignPoint','invalidSource','unavailableBinding']);

function selectedPatch(scene,report,overrides,layers,directory,points) {
  const picked = report.changes.filter(c => !c.blocked && (overrides.get(c) ?? !c.confirm));
  if (!picked.length) return {picked,scene};
  try {
    const next = previewDrawing(scene,picked,layers);
    const remaining = auditEquipment(next,directory,points,new Set()).issues.filter(i => invalidReferences.has(i.code));
    if (remaining.length) {
      const first = remaining[0], name = directory.equipment.find(d => d.equipmentId === first.equipmentId)?.name;
      return {picked,scene:next,error:'仍有 '+remaining.length+' 处引用无法保存。'+(name || first.equipmentId)+' · '+first.message+'。请勾选相应变更或先处理关联。'};
    }
    return {picked,scene:next};
  } catch (e) {
    return {picked,error:e.message};
  }
}

function downloadReport(page,scene,report,picked) {
  const changes = report.changes.map(({equipmentId,elementId,action,detail},i) =>
    ({equipmentId,elementId,action,detail,selected:picked.includes(report.changes[i])}));
  const data = {schemaVersion:1,projectId:page.projectId,screenId:scene.screenId,revisionId:page.revisionId,
    revisionRowVersion:page.revisionRowVersion,issues:report.issues,changes,error:report.error};
  const link = document.createElement('a');
  link.href = URL.createObjectURL(new Blob([JSON.stringify(data,null,2)],{type:'application/json'}));
  link.download = scene.screenId+'-model-report.json';
  link.click();
  setTimeout(() => URL.revokeObjectURL(link.href),1000);
}

function Scope({directory,drawn,selected,select,locations,byId,collector}) {
  const [station,setStation] = useState(''), [area,setArea] = useState(''), [filter,search] = useState('');
  const visible = useMemo(() => {
    const areas = new Set([area]);
    if (area) {
      const children = new Map();
      for (const a of directory.areas) {
        if (!children.has(a.parentAreaId)) children.set(a.parentAreaId,[]);
        children.get(a.parentAreaId).push(a.areaId);
      }
      for (const id of areas) for (const child of children.get(id) || []) areas.add(child);
    }
    return [...new Set([...drawn,...byId.keys()])].filter(id => {
      const d = byId.get(id);
      return (!station || d?.stationId === station) && (!area || areas.has(d?.areaId)) &&
        [id,d?.code,d?.name,locations.get(id)].join(' ').toLowerCase().includes(filter.trim().toLowerCase());
    });
  },[directory,station,area,filter,drawn,locations,byId]);
  function choose(ids,on) {
    const next = new Set(selected);
    for (const id of ids) on ? next.add(id) : next.delete(id);
    select(next);
  }
  return <aside className="sc-model-scope">
    <div className="sc-model-bar"><strong>设备范围</strong><span>已选 {selected.size} 台</span></div>
    <select aria-label="模型站点" value={station} onChange={e => {setStation(e.target.value);setArea('');}}>
      <option value="">全部站点</option>
      {directory.stations.map(s => <option key={s.stationId} value={s.stationId}>{s.name}</option>)}
    </select>
    <select aria-label="模型区域" value={area} onChange={e => setArea(e.target.value)}>
      <option value="">全部区域及间隔</option>
      {directory.areas.filter(a => !station || a.stationId === station).map(a =>
        <option key={a.areaId} value={a.areaId}>{a.name}{a.code && ' · '+a.code}</option>)}
    </select>
    <input aria-label="搜索模型设备" placeholder="设备名称、编号或位置" value={filter} onChange={e => search(e.target.value)}/>
    <div className="sc-model-bar">
      <button type="button" onClick={() => select(new Set(visible))}>只选筛选结果</button>
      <button type="button" onClick={() => select(new Set(drawn))}>本图</button>
      <button type="button" onClick={() => select(new Set())}>清空</button>
    </div>
    <div className="sc-model-devices">
      {visible.map(id => {
        const d = byId.get(id);
        return <label key={id} title={[d?.name,locations.get(id),id].filter(Boolean).join(' · ')}>
          <input type="checkbox" aria-label={'选择设备 '+(d?.name || id)} checked={selected.has(id)}
            onChange={e => choose([id],e.target.checked)}/>
          <span>{d?.name || id}<small>{d ? [d.code,locations.get(id)].filter(Boolean).join(' · ') : '目录中已不存在'}</small></span>
          <small>{drawn.has(id) ? '在图' : d.slots.length+' 槽'}</small>
        </label>;
      })}
      {!visible.length && <p>没有匹配的设备。</p>}
    </div>
    <small>{collector ? '集电专图只校验，修改请用装置清单。' : '筛选仅改变列表。未选设备保留原样。'}</small>
  </aside>;
}

function Issues({issues,byId,onLocate,emptyScope}) {
  return <div className="sc-model-table">
    <table><thead><tr><th>级别</th><th>设备</th><th>本图与工程目录</th><th></th></tr></thead><tbody>
      {issues.map((issue,i) => <tr key={i}>
        <td data-level={issue.severity}>{levels[issue.severity]}</td>
        <td>{byId.get(issue.equipmentId)?.name || issue.equipmentId || '未关联'}</td>
        <td>{issue.message}</td>
        <td>{issue.elementId && <button type="button" onClick={() => onLocate(issue.elementId)}>定位</button>}</td>
      </tr>)}
    </tbody></table>
    {!issues.length && <p>{emptyScope ? '本图尚未关联设备。请在左侧选择要核对的设备。' : '当前校验范围内未发现图模差异。'}</p>}
  </div>;
}
function Changes({changes,byId,patch,onChange,onLocate}) {
  return <div className="sc-model-table">
    <table><thead><tr><th>应用</th><th>设备</th><th>模型变更与冲突</th><th></th></tr></thead><tbody>
      {changes.map((c,i) => {
        const name = byId.get(c.equipmentId)?.name || c.equipmentId;
        return <tr key={i}>
          <td><input type="checkbox" aria-label={c.action+' '+name+' '+c.detail}
            checked={patch.picked.includes(c)} disabled={c.blocked} onChange={e => onChange(c,e.target.checked)}/></td>
          <td>{name}</td>
          <td><strong data-level={c.confirm ? 'warning' : c.blocked ? 'muted' : 'change'}>{c.action}</strong>　{c.detail}</td>
          <td>{c.elementId && <button type="button" onClick={() => onLocate(c.elementId)}>定位</button>}</td>
        </tr>;
      })}
    </tbody></table>
    {!changes.length && <p>没有可更新的模型成员。</p>}
  </div>;
}

export function EquipmentModelDialog({scene,page,client,equipmentClient,layers,onExpired,onClose,onApply,onLocate,initialTab,ids}) {
  const linking = initialTab === 'link';
  const [linkId,setLinkId] = useState('');
  const [tab,setTab] = useState(initialTab);
  const [scope,select] = useState(null), [columns,setColumns] = useState(3);
  const [choices,setChoices] = useState(empty), [selection,setSelection] = useState(null);
  const [busy,setBusy] = useState(false), [failure,fail] = useState('');
  const {body,signal,error} = useDirectory(equipmentClient,page,onExpired);
  const directory = body?.directory;
  const drawn = useMemo(() => new Set(scene.elements.map(e => e.equipmentId).filter(Boolean)),[scene]);
  const byId = useMemo(() => new Map(directory?.equipment.map(d => [d.equipmentId,d])),[directory]);
  const locations = useMemo(() => directory && equipmentLocations(directory),[directory]);
  const selected = useMemo(() => linking ? new Set([linkId]) : scope ?? (drawn.size || scene.collector || byId.size > 24 ? drawn : new Set(byId.keys())),
    [scope,drawn,scene,byId,linking,linkId]);
  const devices = useMemo(() => directory?.equipment.filter(d => selected.has(d.equipmentId)),[directory,selected]);
  const {points,error:pointError} = usePoints(client,page,scene,devices,signal,onExpired);
  const link = useMemo(() => {
    if (!linking || !directory || !linkId) return null;
    try {
      if (linkId !== '-' && !byId.has(linkId)) throw new Error('请选择目录中的设备。');
      return {scene:linkDrawing(scene,ids,byId.get(linkId),layers)};
    } catch (e) {return {error:e.message};}
  },[linking,directory,linkId,scene,ids,byId,layers]);
  const report = useMemo(() => linking ? null : points && compare(scene,directory,selected,points,choices,layers,columns),
    [scene,directory,selected,points,choices,layers,columns,linking]);
  const overrides = selection && selection.report === report ? selection.overrides : empty;
  const patch = useMemo(() => report && selectedPatch(scene,report,overrides,layers,directory,points),[scene,report,overrides,layers,directory,points]);
  const alerts = report?.issues.length;
  const sources = new Map();
  for (const issue of report?.issues || []) {
    if (issue.code !== 'multipleSources') continue;
    const binding = byId.get(issue.equipmentId)?.pointBindings.find(b => b.slotId === issue.slotId);
    if (binding) sources.set(binding.pointId,points.get(binding.pointId));
  }
  for (const id of choices.keys()) if (points?.get(id)?.nodes.length > 1) sources.set(id,points.get(id));
  const applying = useRef(false);
  async function verify(exporting = false) {
    if (!points || applying.current || signal.aborted) return;
    if (linking && !link?.scene) return;
    if (!linking && !exporting && (!patch?.scene || patch.error || !patch.picked.length)) return;
    applying.current = true;
    setBusy(true);
    const request = new AbortController(), abort = () => request.abort();
    signal.addEventListener('abort',abort);
    const timer = setTimeout(abort,30000);
    try {
      const latest = checkVersion(page,await equipmentClient.draft(request.signal));
      if (latest.rowVersion !== body.rowVersion || !semanticEqual(latest.directory,directory)) throw new Error(mismatch);
      const verified = await loadModelPoints(client,page,scene,devices,request.signal);
      if (verified.size !== points.size || [...points].some(([id,p]) => !semanticEqual(p,verified.get(id))))
        throw new Error('可见点位或来源发生变化，请重新校验。');
      request.signal.throwIfAborted();
      if (signal.aborted) return;
      if (exporting) downloadReport(page,scene,report,patch.picked);
      else onApply(linking ? link.scene : patch.scene);
    } catch (e) {
      if (signal.aborted) return;
      fail(request.signal.aborted ? '应用前复核超时，请重新打开。' : e.message);
      if (e.status === 401) onExpired?.();
    } finally {
      clearTimeout(timer);
      signal.removeEventListener('abort',abort);
      applying.current = false;
      if (!signal.aborted) setBusy(false);
    }
  }
  if (linking) {
    const members = scene.elements.filter(e => ids.includes(e.id));
    const generated = members.some(e => e.modelRef);
    const trouble = failure || error || pointError || link?.error;
    return <EditorDialog title="关联设备" onClose={onClose} onSubmit={() => verify()}
      description={generated ? '解除后整台设备转为手工图元，保留接线、点位和显示规则。' : '为选中的 '+ids.length+' 个图元指定设备，保留原有外观和绑定。'}
      disabled={!link?.scene || !points || busy || !!trouble} action={linkId === '-' ? '解除设备关联' : '应用关联'}>
      {!error && !failure && <label>设备目录
        <select aria-label="关联目标设备" value={linkId} disabled={busy} onChange={e => setLinkId(e.target.value)}>
          <option value="">请选择</option>
          {members.some(e => e.equipmentId) && <option value="-">解除设备关联</option>}
          {!generated && directory?.equipment.map(d => <option key={d.equipmentId} value={d.equipmentId}>
            {locations.get(d.equipmentId)} · {d.name}（{d.code || d.equipmentId}）
          </option>)}
        </select>
      </label>}
      {trouble && <p role="alert">{trouble}</p>}
    </EditorDialog>;
  }
  const inspect = tab === 'audit';
  const issue = error || failure || pointError || report?.error || patch?.error;
  const next = patch?.scene;
  return <EditorDialog title="图模校验与模型成图"
    description="按设备和槽位 ID 对照工程草稿。仅更新编辑区，不自动接线。"
    onClose={onClose} onSubmit={inspect ? onClose : () => verify()} disabled={busy || (!inspect && (!!issue || !patch?.picked.length))}
    action={inspect ? '结束校验' : busy ? '正在复核…' : '应用所选变更'}>
    <div className="sc-model">
      {error || failure ? <p role="alert">{issue}</p> : !directory ? <p role="status">正在读取设备目录…</p> :
        <fieldset disabled={busy} className="sc-model-grid">
          <Scope {...{directory,drawn,selected,locations,byId,collector:scene.collector}}
            select={ids => {select(ids);setChoices(empty);}}/>
          <section className="sc-model-main">
            <div className="sc-model-bar">
              <div className="sc-model-tabs">
                <button type="button" aria-pressed={inspect} onClick={() => setTab('audit')}>图模校验{report && ' · '+alerts}</button>
                {!scene.collector && <button type="button" aria-pressed={!inspect} onClick={() => setTab('plan')}>
                  {drawn.size ? '增量更新' : '自动成图'}{report && ' · '+report.changes.length}
                </button>}
              </div>
              {!inspect && <select aria-label="成图列数" value={columns} onChange={event => setColumns(Number(event.target.value))}>
                {[1,2,3,4,5,6,7,8].map(n => <option key={n} value={n}>新增设备每行 {n} 列</option>)}
              </select>}
              <button type="button" disabled={!report || busy} onClick={() => verify(true)}>导出报告</button>
            </div>
            {issue && (!inspect || !!pointError || !!report?.error) && <div role="alert">{issue}</div>}
            {!report && !pointError && <p role="status">正在核对点位与采集来源…</p>}
            {!inspect && report && !selected.size && <p>请选择设备或筛选范围，再点击“只选筛选结果”。</p>}
            {report && <>
              {!!sources.size && <div className="sc-model-sources">{[...sources].map(([id,p]) =>
                <label key={id}>{p.name} · {id}
                  <select aria-label={'采集来源 '+id} value={choices.get(id)||''} onChange={e => {
                    const map = new Map(choices);
                    if (e.target.value) map.set(id,e.target.value);
                    else map.delete(id);
                    setChoices(map);
                  }}>
                    <option value="">待选择 · 暂不绑定</option>
                    {p.nodes.map(n => <option key={n} value={n}>{n}</option>)}
                  </select>
                </label>)}</div>}
              {inspect ? <>
                <div className="sc-model-summary">本图关联 {drawn.size} 台　所选 {selected.size} 台　错误 {report.issues.filter(i => i.severity === 'error').length} 项</div>
                <Issues emptyScope={!selected.size && !drawn.size} issues={report.issues} {...{byId,onLocate}}/>
              </> : <>
                {next && <div className="sc-model-preview">
                  <SceneSvg scene={next} hideNavigation/>
                </div>}
                <div className="sc-model-summary">
                  已选 {patch.picked.length} 项变更　{next && next.elements.length+' 个图元 · '+elementReferences(next.elements).length+' 个来源点'}
                  <span>冲突、移除与复核项需逐条勾选</span>
                </div>
                <Changes changes={report.changes} {...{byId,patch,onLocate}}
                  onChange={(c,on) => setSelection({report,overrides:new Map(overrides).set(c,on)})}/>
              </>}
            </>}
          </section>
        </fieldset>}
    </div>
  </EditorDialog>;
}
