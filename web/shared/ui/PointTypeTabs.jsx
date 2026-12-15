import React from 'react';
import {Broadcast, ChartLine, GridFour, ListBullets, SlidersHorizontal, ToggleRight} from '@phosphor-icons/react';
import './controls.css';

export const pointTypeTabs = [['', '全部'], ['signal', '遥信'], ['measurement', '遥测'], ['other', '其他']];
export const fourRemotePointTabs = [['signal','遥信'], ['measurement','遥测'], ['control','遥控'], ['setpoint','遥调']];
const icons = {'':GridFour, signal:Broadcast, measurement:ChartLine, other:ListBullets, control:ToggleRight, setpoint:SlidersHorizontal};

export function PointTypeTabs({types = pointTypeTabs, value, onChange, id, label = '点位类型', disabled = false}) {
  if (!types.length) return null;
  return <nav className="pc-data-type-tabs pc-tabs" role="tablist" aria-label={label}>
    {types.map(([kind, text], index) => {
      const TypeIcon = icons[kind] || ListBullets;
      return <button key={kind} className="pc-tab" id={`${id}-${kind || 'all'}`} type="button"
        role="tab" aria-selected={value === kind} aria-controls={`${id}-panel`}
        aria-disabled={disabled || undefined} tabIndex={value === kind ? 0 : -1}
        onClick={() => {if (!disabled) onChange(kind);}}
        onKeyDown={event => {
          if (disabled) return;
          const count = types.length;
          const next = event.key === 'ArrowRight' ? (index + 1) % count : event.key === 'ArrowLeft' ? (index + count - 1) % count
            : event.key === 'Home' ? 0 : event.key === 'End' ? count - 1 : null;
          if (next === null) return;
          event.preventDefault();
          event.currentTarget.parentElement.children[next]?.focus();
          onChange(types[next][0]);
        }}><TypeIcon aria-hidden="true"/>{text}</button>;
    })}
  </nav>;
}
