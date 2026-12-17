import React from 'react';
import {AuditRefresh} from './components.jsx';
import {logTimePresets} from './log-time.mjs';

export function LogHeader({tabs,busy,onRefresh}) {
  return <div className="pc-iam-toolbar pc-iam-local-audit-toolbar">{tabs}<div className="pc-iam-actions">
    <AuditRefresh label="刷新当前列表" disabled={busy} onRefresh={onRefresh}/>
  </div></div>;
}

export function LogTimeFilters({value,busy,onPreset,onDraft,onClear,actions}) {
  return <div className="pc-log-time-filter">
    <div className="pc-log-time-bar">
      <div className="pc-iam-actions" role="group" aria-label="时间范围（北京时间）">
        <span className="pc-log-filter-label">时间范围</span>
        {logTimePresets.map(([id,label])=><button key={id} type="button" aria-pressed={value.preset===id}
          className={value.preset===id?'pc-iam-primary':undefined} disabled={busy} onClick={()=>onPreset(id)}>{label}</button>)}
        <button type="button" aria-pressed={value.preset==='custom'} className={value.preset==='custom'?'pc-iam-primary':undefined}
          disabled={busy} onClick={()=>onDraft()}>自定义</button>
      </div>
      <div className="pc-iam-actions">{actions}<button type="button" disabled={busy} onClick={onClear}>清除筛选</button></div>
    </div>
    {value.preset==='custom'&&<div className="pc-audit-dates" role="group" aria-label="自定义时间（北京时间）">
      {[['from','开始时间（北京）'],['until','结束时间（北京，不含）']].map(([key,label])=><label key={key}>
        <span>{label}</span><input type="datetime-local" step="1" value={value[key]||''} disabled={busy}
          onChange={event=>onDraft(key,event.target.value)}/>
      </label>)}
    </div>}
  </div>;
}
