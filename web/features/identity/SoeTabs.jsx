import React from 'react';
import {ClipboardText,Pulse} from '@phosphor-icons/react';
export function SoeTabs({tab, onTab, busy=false}) {
  return <div className="pc-tabs" role="tablist" aria-label="日志类型">
    <button className="pc-tab" type="button" role="tab" disabled={busy} aria-selected={tab==='logs'} onClick={()=>onTab('logs')}><ClipboardText aria-hidden="true"/>运行日志</button>
    <button className="pc-tab" type="button" role="tab" disabled={busy} aria-selected={tab==='events'} onClick={()=>onTab('events')}><Pulse aria-hidden="true"/>事件</button>
  </div>;
}
