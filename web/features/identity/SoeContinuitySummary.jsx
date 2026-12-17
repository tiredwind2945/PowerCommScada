import React from 'react';
import {valueLabel} from '../data/model.mjs';

const timeFormat = new Intl.DateTimeFormat('zh-CN', {
  timeZone: 'Asia/Shanghai', year: 'numeric', month: '2-digit', day: '2-digit',
  hour: '2-digit', minute: '2-digit', second: '2-digit', fractionalSecondDigits: 3, hourCycle: 'h23',
});
export function soeDisplayTime(value) {
  if (value == null || value === '') return null;
  const date = new Date(value);
  return Number.isFinite(date.valueOf()) ? timeFormat.format(date) : null;
}
export function soeEventTime(time) {
  if (!time || !/^-?\d+$/.test(time.seconds ?? '') || !Number.isInteger(time.nanos)
      || time.nanos < 0 || time.nanos > 999999999) return null;
  return soeDisplayTime(Number(time.seconds) * 1000 + Math.floor(time.nanos / 1e6));
}
// Use engineering labels only when they belong to the same published revision.
export function soeValueText(value, semantics, unit) {
  const v=value?.value;
  if (value?.kind==='singlePoint' && typeof v==='boolean') {
    if (semantics?.origin==='manual' && semantics.schemaVersion===1)
      return (v?semantics.trueText:semantics.falseText)||String(Number(v));
    if (semantics?.origin==='manual' && semantics.schemaVersion===2) {
      if (String(Number(v))===semantics.openValue) return '分位';
      if (String(Number(v))===semantics.closedValue) return '合位';
    }
    return v?'状态 1':'状态 0';
  }
  if (value?.kind==='enumeration' && typeof value.code==='string') {
    if (semantics?.origin==='manual' && semantics.schemaVersion===2) {
      if (value.code===semantics.openValue) return '分位';
      if (value.code===semantics.closedValue) return '合位';
    }
    return value.code;
  }
  if (value?.kind==='doublePoint') {
    if (semantics?.origin==='manual' && semantics.schemaVersion===2) {
      if (v===semantics.openValue) return '分位';
      if (v===semantics.closedValue) return '合位';
    }
    return ({intermediate:'中间状态',off:'OFF',on:'ON',indeterminate:'不确定'})[v]||'状态变化';
  }
  return [valueLabel(value),unit].filter(Boolean).join(' ');
}

export function SoeDisclosure({label='链路诊断',status,warning,children}) {
  return <details className="pc-soe-health pc-soe-disclosure">
    <summary>{label}{status&&<span className={warning?'pc-log-level':'pc-iam-muted'} data-level={warning?'warning':undefined}>{status}</span>}</summary>
    <div className="pc-soe-disclosure-content">{children}</div>
  </details>;
}

function Incident({row}) {
  const source = row.kind === 'source';
  const interrupted = soeDisplayTime(row.interruptedAt) ?? '时间未知';
  const resumed = soeDisplayTime(row.resumedAt);
  return <li>
    <strong>{source ? '采集通道' : '转发通道'}「{row.name || '未命名'}」</strong>
    <span className="pc-log-level" data-level="warning">{source ? '历史可能有缺口' : '上级接收中断'}</span>
    <p>{interrupted} 中断；{resumed
      ? `${resumed} ${source ? '通信恢复' : '该通道有新会话进入传输态（未确认是原主站）'}`
      : source ? '尚未观察到通信恢复' : '尚未观察到新会话进入传输态'}。</p>
    <p>{source ? '总召只恢复现值，缺失的事件取决于装置是否补发。'
      : '不代表本站丢失；IEC 104 不会自动补发断线期间的 SOE，可在本站查询仍保留的记录。'}</p>
  </li>;
}
export function SoeIncidentList({rows,render}) {
  if (!rows.length) return null;
  return <>
    <ul className="pc-soe-incidents">{rows.slice(0,3).map(render)}</ul>
    {rows.length>3 && <details><summary>查看其余 {rows.length-3} 条诊断</summary>
      <ul className="pc-soe-incidents">{rows.slice(3).map(render)}</ul>
    </details>}
  </>;
}
export function SoeContinuitySummary({diagnostics, buffers, runtimeDetail}) {
  if (!diagnostics) return runtimeDetail ? <SoeDisclosure label="事件记录说明"><p>{runtimeDetail}</p></SoeDisclosure> : null;
  const {storageReady, oldestRetainedAt, newestRetainedAt, uncleanShutdown} = diagnostics;
  const oldest = soeDisplayTime(oldestRetainedAt), newest = soeDisplayTime(newestRetainedAt);
  const rows = [...(diagnostics.channels ?? [])].sort((a,b) =>
    (b.interruptedAt ?? '').localeCompare(a.interruptedAt ?? '') || a.name.localeCompare(b.name, 'zh'));
  const evicted = buffers?.soeDropped;
  const rejected = buffers?.soeRejected;
  const unrecovered=!!(rejected&&rejected!=='0')||uncleanShutdown;
  return <SoeDisclosure label="事件记录说明"
    status={!storageReady?'事件存储不可用':unrecovered?'部分记录可能缺失':rows.length?`有 ${rows.length} 条链路提示`:null}
    warning={!storageReady||unrecovered||!!rows.length}>
    <div className="pc-log-summary"><strong>本机可查范围</strong>
      {storageReady
        ? <span>{oldest ? `最早落盘 ${oldest} · 最近落盘 ${newest || '未知'}` : '暂无已落盘的事件'}</span>
        : <span className="pc-log-level" data-level="error">存储不可用</span>}
      {storageReady && <span>共 {buffers?.soeRetained ?? '—'} 条</span>}
    </div>
    <p className="pc-iam-muted">以上为全机落盘时间（北京），不是设备时标。保留最多 7 天，先到条数或容量上限时会提前淘汰。</p>
    <ul className="pc-soe-incidents">
      {!storageReady && <li><strong>存储故障</strong><p>当前不能读写本机事件历史。请检查磁盘空间和写权限，再重启采集转发服务；重试不会跳过旧位置。</p></li>}
      {rejected && rejected !== '0' && <li><strong>确认未留存 {rejected} 条</strong><p>本机拒收或写入失败，不能靠重新读取找回。</p></li>}
      {uncleanShutdown && <li><strong>进程曾异常退出</strong><p>已落盘记录仍可续读；退出前尚未完成落盘的事件可能缺失。</p></li>}
      {evicted && evicted !== '0' && <li><strong>较早历史已淘汰 {evicted} 条</strong><p>已超出本机保留范围，不是通信中断。</p></li>}
    </ul>
    <SoeIncidentList rows={rows} render={(row,index)=><Incident key={index} row={row}/>}/>
    {!!rows.length && <p className="pc-iam-muted">链路诊断显示当前运行配置下各通道最近一次中断，不是完整故障档案。</p>}
    {!!runtimeDetail && <details><summary>查看运行提示</summary><p>{runtimeDetail}</p></details>}
  </SoeDisclosure>;
}
