import React, {useEffect, useMemo, useRef, useState} from 'react';
import {EditorDialog} from './ComponentPanels.jsx';
import {SceneSvg} from './SceneSvg.jsx';
import {elementBounds} from './geometry.mjs';
import {kinds} from './model.mjs';
import {getSymbolCapabilities} from './symbol-capabilities.mjs';
import {applyAdoption, previewAdoption} from './master-adopt.mjs';
import {checkedScene, includeSnapshot, masterHeads, snapshotChanges, saveSnapshot, versionsOf, removeHistoricSnapshot} from './master-library.mjs';
import {applyUpgradePlan, readDraftRecords, reviewInstances} from './master-updates.mjs';
import './master-dialogs.css';

const labels = new Map(kinds.map(k => [k.kind, k.label]));
const fields = {stroke:'线色', fill:'填充', fillGradient:'渐变', strokeWidth:'线宽', name:'名称', text:'文字',
  x:'横坐标', y:'纵坐标', width:'宽度', height:'高度', rotation:'角度', kind:'图元类型', range:'量程', flow:'流向',
  zones:'警戒区', arc:'圆弧', points:'折点', cornerRadius:'圆角', startAnchor:'起点', endAnchor:'终点',
  bindingSlot:'绑定槽', resourceId:'图片', added:'新增成员', removed:'移除成员', externalWire:'外部接线'};
function display(value) {
  if (value === undefined) return '—';
  if (value === '') return '空文字';
  if (value === 'none') return '无';
  if (typeof value === 'number') return String(+value.toFixed(4));
  if (typeof value !== 'object') return String(value);
  if (value?.key) return value.label + ' · ' + value.key;
  if (value?.elementId) return (value.terminal != null ? '端子 T' + value.terminal : '母线 ' + +(100 * value.busRatio).toFixed(1) + '%') + ' · ' + value.elementId.slice(-8);
  if (Array.isArray(value)) return value.map(p => '(' + display(p.x) + ', ' + display(p.y) + ')').join(' → ');
  return JSON.stringify(value);
}
const entryName = (e, i) => (i + 1) + ' · ' + labels.get(e.kind) + (e.text ? ' ' + e.text : e.bindingSlot ? ' ' + e.bindingSlot.label : '');
function Differences({changes, base, target}) {
  const members = new Map();
  for (const t of [base, target]) t.elements.forEach((e, i) => members.set(e.id, entryName(e, i)));
  if (!changes.length) return <p className="sc-master-empty">没有图元属性差异</p>;
  const changed = new Set(changes.filter(c => !c.kept).map(c => c.memberId));
  const priority = c => !c.kept ? 0 : changed.has(c.memberId) ? 1 : 2;
  const sorted = [...changes].sort((a,b) => priority(a) - priority(b));
  return <table className="sc-master-table sc-master-diff"><thead><tr>
    <th>成员</th><th>属性</th><th>当前值</th><th>目标值</th><th>处理</th>
  </tr></thead><tbody>{sorted.map(({memberId, field, before, after, kept}, i) => {
    const name = members.get(memberId) || (memberId ? '本地 · ' + memberId.slice(-8) : '母版');
    const newSlot = field === 'added' && !kept && target.elements.find(e => e.id === memberId)?.bindingSlot;
    return <tr key={i}><td title={name}>{name}</td><td>{newSlot ? '新增空槽' : fields[field] || field}</td>
      {[before, after].map((v, j) => <td key={j} title={display(v)}>{/^#[\da-f]{6}$/i.test(v) && <i style={{background:v}}/>}
        {['added','removed','kind'].includes(field) ? labels.get(v) || display(v) : display(v)}</td>)}
      <td className={kept ? 'is-kept' : 'is-change'}>{kept ? '保留本地' : '更新'}</td></tr>;
  })}</tbody></table>;
}

function Comparison({before, after, captions, background = '#ffffff'}) {
  const boxes = [before, after].filter(Boolean).flatMap(m => m.elements.map(elementBounds));
  const min = k => Math.min(...boxes.map(b => b[k])), max = k => Math.max(...boxes.map(b => b[k]));
  const left = min('left') - 10, top = min('top') - 10;
  return <div className="sc-master-compare">{[before, after].map((drawing, i) => drawing && <figure key={i}>
    <figcaption>{captions[i]}</figcaption>
    <SceneSvg scene={{...drawing, name:captions[i], background, width:max('right') - left + 10,
      height:max('bottom') - top + 10, elements:drawing.elements.map(e => ({...e, x:e.x - left, y:e.y - top}))}}/>
  </figure>)}</div>;
}
function Notice({error}) {
  return error ? <p className="sc-error" role="alert">{error}</p> : null;
}

export function MasterEditDialog({edit, scene, onLocal, onClose}) {
  const [draft, update] = useState(edit.draft), [index, select] = useState(0), [error, fail] = useState('');
  const {base, memberIds} = edit, active = draft.elements[index], direct = base && !memberIds;
  const changes = base ? snapshotChanges(base, draft) : [];
  const verb = base ? '保存为 v' + draft.master.version : '创建母版';
  function apply() {
    try {
      onLocal(saveSnapshot(scene, {...edit, draft}), verb + ' · ' + draft.name.trim());
    } catch (e) {fail(e.message);}
  }
  const patch = (field, value) => update({...draft, elements:draft.elements.map((e, i) => i === index ? {...e, [field]:value} : e)});
  return <EditorDialog title={base ? '修订组件母版' : '创建组件母版'} onClose={onClose} onSubmit={apply}
    description={memberIds ? '选区将作为此版本的关联实例。真实点位、设备、外部接线和画面跳转仅留在原图。' :
      '母版随当前画面保存。已有实例需要在差异预览中勾选更新。'}
    disabled={!draft.name.trim() || !!base && !changes.length} action={verb}>
    <div className="sc-master-edit">
      <label>母版名称<input value={draft.name} maxLength={128} onChange={e => update({...draft,name:e.target.value})}/></label>
      <Comparison before={base} after={draft} captions={['原母版 v' + base?.master.version, '新母版 v' + draft.master.version]}/>
      {direct && <div className="sc-master-fields">
        <label>母版成员<select value={index} onChange={e => select(Number(e.target.value))}>{draft.elements.map((e, i) =>
          <option key={e.id} value={i}>{entryName(e, i)}</option>)}</select></label>
        {getSymbolCapabilities(active).colorEditable && <>
          {['stroke','fill'].map(k => <label key={k}>{fields[k]}<input value={active[k]} maxLength={7}
            onChange={e => patch(k, e.target.value)}/></label>)}
          <label>线宽<input type="number" min={0} max={20} step={0.5} value={active.strokeWidth}
            onChange={e => patch('strokeWidth', Number(e.target.value))}/></label>
        </>}
        <label>文字<input maxLength={512} value={active.text} onChange={e => patch('text', e.target.value)}/></label>
      </div>}
      {base && <Differences changes={changes} base={base} target={draft}/>}
      <Notice error={error}/>
    </div>
  </EditorDialog>;
}

function flip(set, key) {
  const next = new Set(set);
  if (next.has(key)) next.delete(key); else next.add(key);
  return next;
}

export function MasterAdoptDialog({scene, template, editableIds, onClose, onLocal}) {
  const [selected, choose] = useState(new Set()), [error, fail] = useState('');
  const rows = useMemo(() => previewAdoption(scene, template, {editableIds}), [scene, template, editableIds]);
  const available = rows.filter(r => !r.error);
  function apply() {
    try {
      onLocal(applyAdoption(scene, template, rows.filter(r => selected.has(r.groupId))), '关联已有组 · ' + selected.size + ' 个实例');
    } catch (e) {fail(e.message);}
  }
  return <EditorDialog title="关联已有组" action={'关联 ' + selected.size + ' 个组'} onClose={onClose}
    description={template.name + ' · v' + template.master.version + '　按图元和内部接线匹配，仅添加母版关联，保留现有外观和点位。'}
    onSubmit={apply} disabled={!selected.size}>
    <div className="sc-master-controls"><button type="button" onClick={() => choose(new Set(available.map(r => r.groupId)))}>全选可关联组</button>
      <button type="button" onClick={() => choose(new Set())}>清空</button><span>可关联 {available.length} / {rows.length} 组</span></div>
    {rows.length ? <table className="sc-master-table"><thead><tr><th>设备组</th><th>左上角</th><th>图元</th><th>主绑定</th><th>匹配结果</th></tr></thead>
      <tbody>{rows.map(r => <tr key={r.groupId}><td><label><input type="checkbox" disabled={!!r.error} checked={selected.has(r.groupId)}
        onChange={() => choose(flip(selected,r.groupId))}/>{r.name}</label></td><td>{Math.round(r.left)}, {Math.round(r.top)}</td>
        <td>{r.count}</td><td>{r.boundCount}</td><td className={r.error ? 'is-kept' : 'is-change'}>{r.error || '匹配'}</td></tr>)}</tbody></table>
      : <p className="sc-master-empty">本画面没有尚未关联的普通设备组</p>}
    <Notice error={error}/>
  </EditorDialog>;
}

function useDraftReader({page, client, onExpired}) {
  const ctrl = useRef(null), [loading, setLoading] = useState(false);
  const [error, fail] = useState('');
  useEffect(() => () => ctrl.current?.abort(), [client, page]);
  async function read(ids, accept) {
    ctrl.current?.abort();
    const request = ctrl.current = new AbortController();
    setLoading(true);fail('');
    try {
      const records = await readDraftRecords(client, page, ids, request.signal);
      if (!request.signal.aborted) accept(records);
    } catch (e) {
      if (!request.signal.aborted) {
        fail(e.message);
        if (e.status === 401) onExpired?.();
      }
    } finally {
      if (!request.signal.aborted) setLoading(false);
    }
  }
  return {read, loading, error, fail};
}

export function MasterImportDialog(props) {
  const {page, scene, onClose, onLocal} = props;
  const {read, loading, error, fail} = useDraftReader(props);
  const [templates, change] = useState(null), [index, select] = useState(0);
  const target = templates?.[index];
  function apply() {
    try {
      const next = includeSnapshot(scene, target);
      if (next === scene) throw new Error('此版本已在当前画面中。');
      onLocal(checkedScene(next), '引入母版 · ' + target.name + ' v' + target.master.version);
    } catch (e) {fail(e.message);}
  }
  return <EditorDialog title="从草稿引入母版" action="引入母版" disabled={!target || loading} onSubmit={apply} onClose={onClose}>
    <label>来源画面<select disabled={loading} defaultValue="" onChange={e => {
      select(0);change(null);read([e.target.value], ([record]) => change(masterHeads(record.scene)));
    }}><option disabled value="">选择已保存的草稿画面</option>
      {page.screens.filter(s => s.screenId !== scene.screenId).map(s => <option key={s.screenId} value={s.screenId}>{s.name} · {s.screenId}</option>)}
    </select></label>
    {loading && <p role="status">正在读取母版…</p>}
    {templates?.length === 0 && <p className="sc-master-empty">所选画面没有组件母版</p>}
    {target && <><label>选择母版<select value={index} onChange={e => select(Number(e.target.value))}>{templates.map((t, i) =>
      <option key={t.id} value={i}>{t.name} · v{t.master.version} · {t.master.id.slice(-8)}</option>)}</select></label>
      <Comparison after={target} captions={['', target.name]}/></>}
    <Notice error={error}/>
  </EditorDialog>;
}

function InstanceDetails({plan, row}) {
  const {target, record:{scene}} = plan;
  const [masterOnly, setMasterOnly] = useState(false);
  const mode = masterOnly || !!row.error;
  const {members, base, after, resources} = row;
  const comparison = mode ? {before:base, after:target, captions:['基准母版 v' + base.master.version, '目标母版 v' + target.master.version]}
    : row.current ? {after:{elements:members, resources:scene.resources}, captions:['','当前实例 v' + base.master.version + ' · 已是最新']}
    : {before:{elements:members, resources:scene.resources}, after:{elements:after, resources},
      captions:['现有实例 v' + base.master.version, '更新后 v' + target.master.version]};
  return <section className="sc-master-detail">
    <div className="sc-master-controls">
      <strong title={row.groupId}>{row.name}</strong><span>{row.bindingCount} 项绑定</span>
      {!row.error && !row.current && <button type="button" onClick={() => setMasterOnly(!mode)}>{mode ? '查看实例' : '比较母版'}</button>}
    </div>
    <Notice error={row.error}/>
    {row.changes.some(c => c.field === 'added' && !c.kept && target.elements.find(e => e.id === c.memberId)?.bindingSlot)
      && <p className="sc-field-hint">新增图元含空槽，更新后请单独核对点位绑定。</p>}
    <Comparison {...comparison} background={scene.background}/>
    <div className="sc-master-changes"><Differences base={base} target={target} changes={mode ? snapshotChanges(base, target) : row.changes}/></div>
  </section>;
}

export function MasterUpdateDialog(props) {
  const {scene, template, editableIds, page, dirty, onClose, onLocal, onBatch, saving, groupId} = props;
  const [remote, setRemote] = useState(false), [loaded, setLoaded] = useState(null);
  const [screens, setScreens] = useState(new Set()), [selected, choose] = useState(new Set());
  const [active, focus] = useState(groupId ? scene.screenId + '/' + groupId : '');
  const {read, loading, error, fail} = useDraftReader(props);
  const local = useMemo(() => reviewInstances(scene, template, {scene}, {editableIds:new Set(editableIds)}),
    [scene, template, editableIds]);
  const others = page.screens.filter(s => s.screenId !== scene.screenId);
  const plans = remote ? loaded ?? [] : [local];
  const rows = plans.flatMap(p => p.rows);
  const available = rows.filter(r => !r.error && !r.current);
  const current = rows.find(r => r.key === active) || available[0] || rows[0];
  const currentPlan = plans.find(p => p.rows.includes(current));
  const screenCount = plans.filter(p => p.rows.some(row => selected.has(row.key))).length;
  function reset(mode) {
    choose(new Set());setLoaded(null);setRemote(mode);fail('');focus('');
  }
  function scan() {
    read([...screens], records => setLoaded(records.map(record => reviewInstances(scene, template, record))));
  }
  async function apply() {
    try {
      const updated = applyUpgradePlan(plans, selected);
      if (remote) await onBatch(updated);
      else onLocal(updated[0].scene, '更新 ' + selected.size + ' 个实例 · ' + template.name + ' v' + template.master.version);
    } catch (e) {fail(e.message);}
  }
  return <EditorDialog title="实例版本差异" description={template.name + ' · 目标 v' + template.master.version +
      (remote ? '　勾选结果将一次保存到其他画面的草稿，不会发布。' : '　更新后可整批撤销。点位、设备和已有局部改动保留。')}
    onClose={() => {if (!saving) onClose();}} disabled={saving || loading || !selected.size} onSubmit={apply}
    action={saving ? '正在保存…' : remote ? '保存 ' + screenCount + ' 张草稿 · ' + selected.size + ' 个实例' : '更新 ' + selected.size + ' 个实例'}>
    <div className="sc-master-review">
      <div className="sc-master-controls">
        <button type="button" disabled={saving || loading} aria-pressed={!remote} onClick={() => reset(false)}>当前画面</button>
        <button type="button" disabled={saving || loading || dirty || !others.length} aria-pressed={remote}
          title={dirty ? '先保存当前草稿再跨画面更新' : !others.length ? '没有其他草稿画面' : '跨画面批量更新'} onClick={() => reset(true)}>其他画面</button>
        {remote && loaded && <button type="button" disabled={saving} onClick={() => reset(true)}>重新选画面</button>}
        {remote && !loaded ? <span>已选 {screens.size} / 16 张</span> : <>
          <span>共 {rows.length} 个实例 · 可更新 {available.length} · 冲突 {rows.filter(r => r.error).length}</span>
          <button type="button" disabled={!available.length || saving} onClick={() => choose(new Set(available.map(r => r.key)))}>全选可更新</button>
          <button type="button" disabled={!selected.size || saving} onClick={() => choose(new Set())}>清空</button>
        </>}
      </div>
      {remote && !loaded ? <>
        <div className="sc-master-pick">{others.map(s => <label key={s.screenId}><input type="checkbox" checked={screens.has(s.screenId)}
          disabled={loading || screens.size >= 16 && !screens.has(s.screenId)} onChange={() => setScreens(flip(screens, s.screenId))}/>
          {s.name} <small>{s.screenId}</small></label>)}</div>
        <button type="button" disabled={loading || !screens.size} onClick={scan}>{loading ? '正在读取…' : '读取实例差异'}</button>
      </> : <div className="sc-master-layout">
        <section className="sc-master-list" aria-label="关联实例">
          {plans.map(p => <React.Fragment key={p.record.scene.screenId}>
            <h3>{p.record.scene.name} · {p.rows.length}</h3>
            {!p.rows.length && <p className="sc-master-empty">没有关联实例</p>}
            {p.rows.map(r => <div key={r.key} className={current === r ? 'is-active' : ''}>
              <input type="checkbox" aria-label={'更新 ' + r.name} checked={selected.has(r.key)} disabled={r.current || !!r.error || saving}
                onChange={() => {choose(flip(selected, r.key));focus(r.key);}}/>
              <button type="button" title={r.groupId} onClick={() => focus(r.key)}>
                <strong>{r.name}</strong><small>{r.error ? '冲突' : r.current ? '已是最新' : 'v' + r.base.master.version + ' → v' + template.master.version}</small>
                <span>{r.error || ('更新 ' + r.changes.filter(c => !c.kept).length + ' 项 · 保留 ' + r.changes.filter(c => c.kept).length + ' 项')}</span>
              </button>
            </div>)}
          </React.Fragment>)}
        </section>
        {current ? <InstanceDetails key={current.key} row={current} plan={currentPlan}/> :
          <p className="sc-master-empty">可从组件库插入母版，或将已有设备组关联到此母版。</p>}
      </div>}
      <Notice error={error}/>
    </div>
  </EditorDialog>;
}

export function MasterHistoryDialog({scene, template, onClose, onLocal}) {
  const versions = versionsOf(scene, template.master.id);
  const [index, select] = useState(versions.length > 1 ? 1 : 0);
  const [error, fail] = useState('');
  const selected = versions[index];
  const instanceCount = t => new Set(scene.elements.filter(e => e.componentRef?.templateId === t.id).map(e => e.groupId)).size;
  const removable = index > 0 && !instanceCount(selected);
  function remove() {
    try {onLocal(removeHistoricSnapshot(scene,selected), '移除本图旧版 · ' + selected.name + ' v' + selected.master.version);}
    catch (e) {fail(e.message);}
  }
  return <EditorDialog title="母版版本记录" description={template.name + ' · 本图保留 ' + versions.length + ' 个版本'}
    action="移除本图旧版" disabled={!removable} onSubmit={remove} onClose={onClose}>
    <label>对比版本<select value={index} onChange={e => select(Number(e.target.value))}>
      {versions.map((t,i) => <option key={t.id} value={i}>v{t.master.version} · {t.name} · 本图 {instanceCount(t)} 个实例{i ? '' : ' · 最新'}</option>)}
    </select></label>
    <Comparison before={index ? selected : null} after={template}
      captions={['历史版本 v' + selected.master.version, '当前母版 v' + template.master.version]}/>
    {!!index && <Differences base={selected} target={template} changes={snapshotChanges(selected,template)}/>}
    {removable && <p className="is-kept">移除会让其他画面的此版本实例失去升级基准。请先确认这些画面已完成更新。</p>}
    <Notice error={error}/>
  </EditorDialog>;
}
