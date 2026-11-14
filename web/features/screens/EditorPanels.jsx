import React, {useRef} from 'react';

export function editorTabIds(id, itemId) {
  return {tab: `${id}-tab-${itemId}`, panel: `${id}-panel-${itemId}`};
}

export function editorTabKeyIndex(key, index, count) {
  if (!Number.isInteger(count) || count < 1 || !Number.isInteger(index) || index < 0 || index >= count) return undefined;
  const next = {ArrowRight: (index + 1) % count, ArrowLeft: (index + count - 1) % count,
    Home: 0, End: count - 1};
  return Object.hasOwn(next, key) ? next[key] : undefined;
}

export function clampPanelWidth(value) {
  return Math.max(180, Math.min(420, Math.round(value)));
}

export function panelPointerWidth(side, width, startX, nextX) {
  return clampPanelWidth(width + (nextX - startX) * (side === 'left' ? 1 : -1));
}

export function panelKeyWidth(side, width, key) {
  if (!['ArrowLeft', 'ArrowRight', 'Home', 'End'].includes(key)) return undefined;
  return clampPanelWidth(key === 'Home' ? 180 : key === 'End' ? 420
    : width + (key === 'ArrowRight' ? 16 : -16) * (side === 'left' ? 1 : -1));
}

export function EditorTabs({id, label, items, value, onChange}) {
  const ref = useRef(null);
  const choose = (index, focus = false) => {
    onChange(items[index].id);
    if (focus) ref.current?.querySelectorAll('[role="tab"]')[index]?.focus();
  };
  return <div className="sc-panel-tabs pc-tabs" role="tablist" aria-label={label} aria-orientation="horizontal" ref={ref}>
    {items.map((item, index) => <button type="button" key={item.id} id={editorTabIds(id, item.id).tab}
      role="tab" aria-selected={value === item.id} aria-controls={editorTabIds(id, item.id).panel}
      tabIndex={value === item.id ? 0 : -1} className={value === item.id ? 'pc-tab is-active' : 'pc-tab'}
      onClick={() => choose(index)} onKeyDown={event => {
        const next = editorTabKeyIndex(event.key, index, items.length);
        if (next !== undefined) {event.preventDefault();event.stopPropagation();choose(next, true);}
      }}>{item.label}</button>)}
  </div>;
}

export function PanelResizeHandle({side, value, onChange}) {
  const gesture = useRef(null);
  const update = next => onChange(clampPanelWidth(next));
  return <div className={`sc-panel-resizer sc-panel-resizer-${side}`} role="separator" aria-label={side === 'left' ? '调整图库宽度' : '调整属性宽度'}
    aria-orientation="vertical" aria-valuemin={180} aria-valuemax={420} aria-valuenow={value} aria-valuetext={`${value} 像素`} tabIndex={0}
    onPointerDown={event => {
      if (event.button !== 0) return;
      event.preventDefault();gesture.current = {x: event.clientX, width: value};event.currentTarget.setPointerCapture(event.pointerId);
    }} onPointerMove={event => {if (gesture.current) update(panelPointerWidth(side, gesture.current.width, gesture.current.x, event.clientX));}}
    onPointerUp={() => {gesture.current = null;}} onPointerCancel={() => {gesture.current = null;}}
    onLostPointerCapture={() => {gesture.current = null;}} onKeyDown={event => {
      const next = panelKeyWidth(side, value, event.key);
      if (next === undefined) return;
      event.preventDefault();event.stopPropagation();
      update(next);
    }} />;
}
