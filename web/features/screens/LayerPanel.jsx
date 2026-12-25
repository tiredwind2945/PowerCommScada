import React, {useEffect, useId, useRef, useState} from 'react';
import {Check, Eye, EyeSlash, Lock, LockOpen, PencilSimple, Plus, Trash} from '@phosphor-icons/react';
import {HelpTooltip, IconButton, Tooltip} from '../../shared/ui/Tooltip.jsx';
import {addDrawingLayer, assignLayer, changeDrawingLayer, deleteDrawingLayer, layerOf} from './drawing-layers.mjs';
import {selectedElementIds} from './geometry.mjs';
import './drawing-layers.css';

export function LayerPanel({scene, state, editable, selection, onChange, onCurrent, onSolo, onSelect}) {
  const {layers, current, isolated, counts, writable, selectable, protectedIds} = state;
  const [draft, setDraft] = useState(null);
  const [error, setError] = useState('');
  const errorId = useId();
  const input = useRef(null);
  const currentRow = useRef(null);
  const selected = selectedElementIds(scene, selection);
  const selectedSet = new Set(selected);
  const members = current ? selectable.elements.filter(e => layerOf(e) === current.id).map(e => e.id) : [];
  const canMove = editable && current && !selected.some(id => protectedIds.has(id))
    && scene.elements.some(e => selectedSet.has(e.id) && layerOf(e) !== current.id);

  useEffect(() => {
    setDraft(null);
    setError('');
  }, [scene.screenId]);
  useEffect(() => {
    if (draft?.id && !state.byId.has(draft.id)) setDraft(null);
  }, [draft?.id, state.byId]);
  useEffect(() => {
    currentRow.current?.scrollIntoView({block: 'nearest'});
  }, [current?.id]);

  function run(action) {
    setError('');
    try {
      action();
    } catch (reason) {
      setError(reason?.message || '图层操作失败。');
    }
  }

  function editName(layer) {
    setError('');
    setDraft({id: layer?.id, name: layer?.name ?? ''});
  }

  function cancel() {
    setError('');
    setDraft(null);
  }

  function submit(event) {
    event.preventDefault();
    if (!editable) return;
    run(() => {
      if (draft.id) {
        onChange(changeDrawingLayer(scene, draft.id, {name: draft.name}), '重命名图层');
      } else {
        const next = addDrawingLayer(scene, draft.name);
        onChange(next, '新建图层');
        if (isolated) onSolo('');
        onCurrent(next.drawingLayers.at(-1).id);
      }
      setDraft(null);
    });
    input.current?.focus();
  }

  function toggle(layer, key, label) {
    run(() => {
      onChange(changeDrawingLayer(scene, layer.id, {[key]: !layer[key]}), label);
      if (isolated === layer.id && !layer[key]) onSolo('');
    });
  }

  const notice = error && <p className="sc-layer-error" role="alert" id={errorId}>{error}</p>;
  const form = draft && <form className="sc-layer-form" key={draft.id ?? 'new'} onSubmit={submit}
    onKeyDown={event => {
      if (event.key === 'Escape' && !event.nativeEvent.isComposing) {
        event.stopPropagation();
        cancel();
      }
    }}>
    <label className="pc-field">图层名称
      <input ref={input} autoFocus required maxLength={48} disabled={!editable} value={draft.name}
        aria-invalid={!!error} aria-describedby={error ? errorId : undefined}
        onFocus={event => event.target.select()}
        onChange={event => {setError('');setDraft({...draft, name: event.target.value});}} />
    </label>
    {notice}
    <div className="sc-layer-actions">
      <button type="button" onClick={cancel}>取消</button>
      <button type="submit" className="sc-primary" disabled={!editable}>{draft.id ? '确认更名' : '创建图层'}</button>
    </div>
  </form>;

  return <section className="sc-layer-panel" aria-label="图层管理">
    <div className="sc-layer-tools">
      <div className="sc-layer-heading">
        <button type="button" disabled={!editable || !!draft || layers.length >= 64} onClick={() => editName()}>
          <Plus size={16} aria-hidden="true" />新建图层
        </button>
        <span>{layers.length} / 64</span>
        <HelpTooltip label="图层编辑说明" content="显隐和锁定仅在编辑时生效。预览和运行仍显示全部图层，点位订阅不变。只有可见且未锁定的图层可设为当前层。" />
      </div>
      {!draft?.id && form}
      {!draft && notice}
      <div className="sc-layer-actions">
        <button type="button" disabled={!editable || !members.length || !!draft}
          onClick={() => run(() => onSelect(selectedElementIds(selectable, members)))}>选中本层</button>
        <button type="button" disabled={!canMove || !!draft}
          onClick={() => run(() => onChange(assignLayer(scene, selected, current.id), '移入当前层'))}>移入当前层</button>
      </div>
      <button type="button" disabled={!!draft || (!isolated && (!current || !editable || layers.length < 2))}
        aria-pressed={!!isolated} onClick={() => run(() => onSolo(isolated ? '' : current.id))}>
        <Eye size={16} aria-hidden="true" />{isolated ? '退出独显' : '只看当前层'}
      </button>
      {!current && <p role="status">没有可绘制的图层，请显示并解锁一个图层。</p>}
    </div>
    <ul className="sc-layer-list">
      {layers.map(layer => {
        const {id, name, hidden, locked} = layer;
        const active = current?.id === id;
        const count = counts.get(id);
        const visibility = (hidden ? '显示图层 ' : '隐藏图层 ') + name;
        const lock = (locked ? '解锁图层 ' : '锁定图层 ') + name;
        const blocked = !editable || !!draft;
        const deleteHint = id === 'base' ? '默认层不能删除' : locked ? '请先解锁图层' : count ? '仅可删除空图层' : '';
        const switchHint = hidden ? '请先显示图层' : locked ? '请先解锁图层'
          : isolated && !active ? '请先退出独显' : active ? '当前图层' : '切换图层';
        return <li key={id} aria-current={active ? 'true' : undefined} ref={active ? currentRow : undefined}>
          <div className="sc-layer-row">
            <Tooltip content={switchHint + ' ' + name} className="sc-layer-target">
              <button type="button" aria-pressed={active} aria-label={'切换图层 ' + name}
                disabled={blocked || !writable.includes(layer)} onClick={() => run(() => onCurrent(id))}>
                <strong>{name}</strong>
                <span>{active && <Check size={14} weight="bold" aria-hidden="true" />}图元 {count}</span>
              </button>
            </Tooltip>
            <IconButton label={visibility} disabled={blocked} icon={hidden ? <EyeSlash /> : <Eye />}
              onClick={() => toggle(layer, 'hidden', visibility)} />
            <IconButton label={lock} disabled={blocked} icon={locked ? <Lock weight="fill" /> : <LockOpen />}
              onClick={() => toggle(layer, 'locked', lock)} />
            <IconButton label={'重命名图层 ' + name} disabled={blocked} icon={<PencilSimple />}
              onClick={() => editName(layer)} />
            <IconButton label={'删除图层 ' + name} disabled={blocked || !!deleteHint} help={deleteHint} icon={<Trash />}
              className="sc-layer-delete" onClick={() => run(() => {
                onChange(deleteDrawingLayer(scene, id), '删除空图层');
                if (isolated === id) onSolo('');
              })} />
          </div>
          {draft?.id === id && form}
        </li>;
      })}
    </ul>
  </section>;
}
