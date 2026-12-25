import React, {useEffect, useRef, useState} from 'react';
import {flushSync} from 'react-dom';
import {SceneSvg} from './SceneSvg.jsx';
import {kinds} from './model.mjs';
import NumericField from './NumericField.jsx';
import {directoryOptions, resolveDirectoryChoice, resolveRetainedChoice, selectedDirectoryPoints} from './binding-directory.mjs';
import {createDeferredDialogSubmit} from './dialog-submit.mjs';

const labels = Object.fromEntries(kinds.map(item => [item.kind, item.label]));
export function componentPreviewScene(template) {
  return {schemaVersion: 1, projectId: 'preview', screenId: template.id, name: template.name,
    width: Math.max(100, template.width), height: Math.max(100, template.height),
    background: '#ffffff', gridSize: 20, elements: template.elements, resources: template.resources};
}
export function EditorDialog({title, description, onClose, children, onSubmit, action = '确定', disabled = false}) {
  const ref = useRef(null), latest = useRef({onSubmit, disabled}), submitter = useRef(null);
  latest.current = {onSubmit, disabled};
  useEffect(() => {
    const controller = createDeferredDialogSubmit({getForm: () => ref.current, getLatest: () => latest.current,
      schedule: callback => requestAnimationFrame(callback), cancel: frame => cancelAnimationFrame(frame),
      commitFocusedField: form => {
        const active = form.ownerDocument?.activeElement;
        if (active && form.contains(active)) flushSync(() => active.blur?.());
      }});
    submitter.current = controller;
    return () => {controller.dispose();if (submitter.current === controller) submitter.current = null;};
  }, []);
  useEffect(() => {
    const previous = document.activeElement;
    ref.current?.querySelector('input,select,button')?.focus();
    return () => previous?.focus?.();
  }, []);
  const key = event => {
    event.stopPropagation();
    if ((event.ctrlKey || event.metaKey) && event.key.toLowerCase() === 's') {event.preventDefault();submitter.current?.request();}
    if (event.key === 'Escape') {event.preventDefault();onClose();}
    if (event.key === 'Tab') {
      const items = [...ref.current.querySelectorAll('input,select,button,textarea')].filter(item => !item.disabled);
      if (event.shiftKey && document.activeElement === items[0]) {event.preventDefault();items.at(-1)?.focus();}
      if (!event.shiftKey && document.activeElement === items.at(-1)) {event.preventDefault();items[0]?.focus();}
    }
  };
  return <div className="sc-dialog-backdrop" onPointerDown={event => {if (event.target === event.currentTarget) onClose();}}>
    <form className="sc-component-dialog" ref={ref} role="dialog" aria-modal="true" aria-label={title}
      onKeyDown={key} onSubmit={event => {event.preventDefault();submitter.current?.request();}}>
      <div className="sc-dialog-heading"><div><h2>{title}</h2>{description && <p>{description}</p>}</div>
        <button type="button" aria-label={`关闭${title}`} onClick={onClose}>×</button></div>
      <div className="sc-dialog-body">{children}</div>
      <div className="sc-dialog-footer"><button type="button" onClick={onClose}>取消</button>
        <button className="sc-primary" type="submit" disabled={disabled}>{action}</button></div>
    </form>
  </div>;
}
export function ComponentLibrary({templates, editable, onInsert, onDelete, onExport, onImport, onCapture, canCapture, onMaster, canImportMaster, canRevise}) {
  const [search, setSearch] = useState('');
  return <div className="sc-component-library">
    <label className="sc-search-field"><input aria-label="搜索组件模板" placeholder="搜索设备组件…" value={search} onChange={e => setSearch(e.target.value)} /></label>
    <button type="button" disabled={!editable || !canCapture} onClick={onCapture}>将选区保存为组件</button>
    {onMaster && <div className="sc-master-creation">
      <button type="button" disabled={!editable || !canCapture} onClick={() => onMaster('capture')}>选区建母版</button>
      <button type="button" disabled={!editable || !canImportMaster} title="从其他画面的草稿引入母版" onClick={() => onMaster('import')}>引入母版</button>
    </div>}
    <div className="sc-component-library-actions"><label className={`sc-upload ${!editable ? 'sc-disabled' : ''}`}>导入组件<input aria-label="导入组件模板" type="file" accept="application/json,.json" disabled={!editable} onChange={onImport} /></label></div>
    <div className="sc-component-cards">{templates.filter(t => t.name.toLowerCase().includes(search.toLowerCase())).map(template => <article key={(template.builtin ? 'built:' : 'custom:') + template.id} className="sc-component-card">
      <button type="button" className="sc-component-insert" disabled={!editable} aria-label={`插入组件 ${template.name}`} onClick={() => onInsert(template)}>
        <div className="sc-component-thumbnail"><SceneSvg scene={componentPreviewScene(template)} zoom={.25} /></div>
        <strong>{template.name}</strong><span>{template.elements.length} 个图元 · {new Set(template.elements.filter(e => e.bindingSlot).map(e => e.bindingSlot.key)).size} 个绑定槽</span>
      </button>
      <div className="sc-component-card-actions"><span>{template.master ? '母版 v' + template.master.version : template.builtin ? '内置组件' : '画面组件'}</span>
        {onMaster && template.master && <button type="button" disabled={!editable} onClick={() => onMaster('history', template)}>版本记录</button>}
        {onMaster && !template.master && <button type="button" disabled={!editable} onClick={() => onMaster('edit', template)}>建母版</button>}
        <button type="button" aria-label={`导出组件 ${template.name}`} onClick={() => onExport(template)}>导出</button>
        {!template.builtin && <button type="button" aria-label={`删除组件 ${template.name}`} disabled={!editable} onClick={() => onDelete(template)}>删除</button>}</div>
      {onMaster && template.master && <div className="sc-master-toolbar">
        <button type="button" disabled={!editable} onClick={() => onMaster('edit', template)}>修订母版</button>
        <button type="button" disabled={!editable || !canRevise(template)} title="选中此母版的最新实例后，将画布上的修改存为新版本" onClick={() => onMaster('capture', template)}>用实例修订</button>
        <button type="button" disabled={!editable} onClick={() => onMaster('adopt', template)}>关联已有组</button>
        <button type="button" disabled={!editable} onClick={() => onMaster('review', template)}>版本差异</button>
      </div>}
    </article>)}</div>
    <p className="sc-field-hint">组件模板随画面草稿保存。插入后通过绑定槽选择工程逻辑点。</p>
  </div>;
}
export function SaveComponentDialog({template, onClose, onSave, error}) {
  const [draft, setDraft] = useState(template);
  const update = (id, fields) => setDraft(t => {
    const key = t.elements.find(e => e.id === id)?.bindingSlot?.key;
    return {...t, elements: t.elements.map(e => e.id === id || (key && !Object.hasOwn(fields, 'key') && e.bindingSlot?.key === key)
      ? {...e, bindingSlot: {...e.bindingSlot, ...fields}} : e)};
  });
  const candidates = draft.elements.filter(e => e.bindingSlot || !['rectangle', 'ellipse', 'wire', 'image'].includes(e.kind));
  return <EditorDialog title="保存设备组件" description="为设备的状态和量测命名；插入时再选择实际逻辑点。" onClose={onClose} onSubmit={() => onSave(draft)} action="保存到画面组件库">
    <label>组件名称<input aria-label="组件名称" maxLength="128" value={draft.name} required onChange={e => setDraft({...draft, name: e.target.value})} /></label>
    <div className="sc-component-preview"><SceneSvg scene={componentPreviewScene(draft)} zoom={.5} /></div>
    <h3>绑定槽</h3><p className="sc-field-hint">相同槽键共享逻辑点与显示设置。关闭插槽后保留为静态图元。</p>
    <div className="sc-slot-editor">{candidates.map((element, index) => <div className="sc-slot-row" key={element.id}>
      <label className="sc-slot-toggle"><input type="checkbox" aria-label={`启用插槽 ${element.id}`} checked={!!element.bindingSlot} onChange={e => {
        if (e.target.checked) {const used = new Set(draft.elements.map(item => item.bindingSlot?.key));let n = 1;while (used.has(`slot-${n}`)) n++;update(element.id, {key: `slot-${n}`, label: (element.text || labels[element.kind]).slice(0, 128), property: ['value', 'bar', 'gauge', 'trend'].includes(element.kind) ? 'value' : 'state', unit: '', decimals: 2});}
        else setDraft(t => ({...t, elements: t.elements.map(item => {if (item.id !== element.id) return item;const copy = {...item};delete copy.bindingSlot;return copy;})}));
      }} />{labels[element.kind]}{element.text && ` · ${element.text}`}</label>
      {element.bindingSlot && <div className="sc-slot-fields"><label>槽键<input aria-label={`插槽键 ${element.id}`} maxLength="64" value={element.bindingSlot.key} onChange={e => update(element.id, {key: e.target.value})} /></label>
        <label>名称<input aria-label={`插槽名称 ${element.id}`} maxLength="128" value={element.bindingSlot.label} onChange={e => update(element.id, {label: e.target.value})} /></label>
        <label>显示<select aria-label={`插槽属性 ${element.id}`} value={element.bindingSlot.property} onChange={e => update(element.id, {property: e.target.value})}><option value="value">数值</option><option value="state">状态</option></select></label>
        <label>单位<input aria-label={`插槽单位 ${element.id}`} maxLength="32" value={element.bindingSlot.unit} onChange={e => update(element.id, {unit: e.target.value})} /></label><label>小数位<NumericField aria-label={`插槽精度 ${element.id}`} resetKey={`${draft.id}:${element.bindingSlot.key}`} min={0} max={6} integer value={element.bindingSlot.decimals} onCommit={value => update(element.id, {decimals: value})} /></label>
      </div>}
    </div>)}</div>{error && <p className="sc-error" role="alert">{error}</p>}
  </EditorDialog>;
}
const stateMappings = mode => ['true', 'false', 'on', 'off'].map((value, i) => ({value,
  color: mode === 'alarm' ? i % 2 === 0 ? '#dc2626' : '#16a34a' : mode === 'switch' ? i % 2 === 0 ? '#dc2626' : '#16a34a' : i % 2 === 0 ? '#16a34a' : '#64748b',
  label: ({run: ['运行', '停止'], alarm: ['报警', '正常'], switch: ['合闸', '分闸'], boolean: ['是', '否']}[mode] || ['是', '否'])[i % 2]}));
export function BatchBindingDialog({slots, choices, loaded, more, onLoad, onClose, onApply, error,
  search = '', onSearch, busy = false, directoryError = '', directoryVersion}) {
  const emptyAssignments = () => Object.fromEntries(slots.map(slot => [slot.key, {choice: '', mode: 'boolean'}]));
  const [assignments, setAssignments] = useState(emptyAssignments), [retained, setRetained] = useState({});
  const version = useRef(directoryVersion), slotSignature = slots.map(slot => slot.key).join('\0'), previousSlots = useRef(slotSignature);
  useEffect(() => {
    if (Object.is(version.current, directoryVersion) && previousSlots.current === slotSignature) return;
    version.current = directoryVersion;previousSlots.current = slotSignature;
    setAssignments(emptyAssignments());setRetained({});
  }, [directoryVersion, slotSignature]);
  const sameVersion = Object.is(version.current, directoryVersion) && previousSlots.current === slotSignature;
  const complete = loaded && !busy && sameVersion && slots.every(slot => assignments[slot.key]?.choice === 'clear'
    || resolveRetainedChoice(choices, retained[slot.key], assignments[slot.key]?.choice));
  const choose = (slot, choice) => {
    const point = resolveDirectoryChoice(choices, choice);
    setAssignments(previous => ({...previous, [slot]: {...previous[slot], choice}}));
    setRetained(previous => {
      const next = {...previous};
      if (point) next[slot] = {choice, point: structuredClone(point)};
      else if (choice !== previous[slot]?.choice) delete next[slot];
      return next;
    });
  };
  return <EditorDialog title="组件批量绑定" description="一次核对并应用全部插槽；仅使用当前草稿的授权点目录。" onClose={onClose} disabled={!complete}
    action="应用全部绑定" onSubmit={() => onApply(Object.fromEntries(slots.map(slot => {
      const row = assignments[slot.key];
      if (row.choice === 'clear') return [slot.key, null];
      const [pointId, nodeId] = JSON.parse(row.choice);
      return [slot.key, {pointId, nodeId, ...(slot.property === 'state' ? {states: stateMappings(row.mode)} : {})}];
    })), selectedDirectoryPoints(assignments, retained, choices))}>
    <div className="sc-binding-directory-tools"><button type="button" disabled={busy} onClick={() => onLoad(false)}>读取授权点目录</button>
      {more && <button type="button" disabled={busy} onClick={() => onLoad(true)}>读取下一页</button>}<span>{choices.length} 个匹配点</span></div>
    <label>搜索点位<input aria-label="批量绑定搜索点位" maxLength={128} value={search} onChange={e => onSearch?.(e.target.value)}
      onKeyDown={event => {if (event.key === 'Enter') {event.preventDefault();event.stopPropagation();if (!busy) onLoad(false);}}} placeholder="在工程点目录中搜索点名或 ID" /></label>
    {busy && <p className="sc-field-hint" role="status">正在读取匹配点位…</p>}
    {directoryError && <p className="sc-error" role="alert">{directoryError}</p>}
    <p className="sc-field-hint">已选点位会保留，可继续搜索其他插槽需要的点。</p>
    <div className="sc-batch-binding-rows">{slots.map(slot => <section key={slot.key} className="sc-batch-binding-row">
      <div><strong>{slot.label}</strong><small>{slot.key} · {slot.property === 'state' ? '状态' : '数值'}{slot.unit && ` · ${slot.unit}`}</small></div>
      <label>逻辑点<select aria-label={`批量绑定 ${slot.label}`} disabled={!loaded || busy || !sameVersion} value={assignments[slot.key]?.choice || ''} onChange={e => choose(slot.key, e.target.value)}>
        <option value="">选择逻辑点与来源</option><option value="clear">清除绑定</option>
        {directoryOptions(choices, retained[slot.key], assignments[slot.key]?.choice).map(({key, point, nodeId, retained: kept}) => <option value={key} key={key}>{point.name || point.pointId} · {point.pointId} / {nodeId}{kept && '（已选择）'}</option>)}
      </select></label>
      {slot.property === 'state' && <label>状态文字<select aria-label={`状态文字 ${slot.label}`} value={assignments[slot.key]?.mode || 'boolean'} onChange={e => setAssignments(previous => ({...previous, [slot.key]: {...previous[slot.key], mode: e.target.value}}))}>
        <option value="boolean">是 / 否</option><option value="run">运行 / 停止</option><option value="alarm">报警 / 正常</option><option value="switch">合闸 / 分闸</option>
      </select></label>}
    </section>)}</div>{error && <p className="sc-error" role="alert">{error}</p>}
  </EditorDialog>;
}
