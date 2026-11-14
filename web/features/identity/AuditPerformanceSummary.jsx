import React from 'react';
import {performanceWindows,performanceSegments,performanceClockGap} from './audit-categories.mjs';
import {auditDisplayTime} from './audit-presentation.mjs';
export function AuditPerformanceSummary({rows,offset}){
  const windows=performanceWindows(rows),latest=windows.at(-1);
  if(!latest)return null;
  const plot=windows.filter(w=>!performanceClockGap(w)),segments=performanceSegments(windows);
  const minimum=plot.length?Math.min(...plot.map(w=>w.end)):0,maximum=plot.length?Math.max(...plot.map(w=>w.end)):minimum;
  const top=Math.max(1,...plot.map(w=>Math.max(w.meanDurationMs,w.p95UpperMs)));
  const x=p=>40+(maximum===minimum?270:(p.end-minimum)/(maximum-minimum)*540),y=value=>130-value/top*108;
  const path=(segment,key)=>segment.map((p,i)=>`${i?'L':'M'} ${x(p)} ${y(p[key])}`).join(' ');
  return <section className="pc-audit-performance" aria-label="当前已读取 HTTP 性能窗口">
    <div className="pc-audit-performance-stats">{[['HTTP 最新留存窗口请求',latest.requestCount],['平均耗时',`${latest.meanDurationMs} ms`],['P95 桶上界',`${latest.p95UpperMs} ms`],['服务错误（5xx）',latest.errorCount]].map(([label,value])=><div key={label}><span>{label}</span><strong>{value}</strong></div>)}</div>
    <p className="pc-iam-muted">最新留存窗口结束 {auditDisplayTime(latest.windowEndedAt,offset)} · 本次已读取 {windows.length} 个窗口</p>
    {windows.some(performanceClockGap)&&<p role="status">部分窗口的 UTC 时标发生跳变，已从趋势连线中排除；原始时标和统计保留在详情中。</p>}
    {plot.length>0&&<div className="pc-audit-chart-viewport" role="group" aria-label="性能趋势图，可横向滚动"><svg viewBox="0 0 620 164" role="img" aria-label="已读取窗口平均耗时与 P95 桶上界趋势，窗口不连续时不连线"><title>平均耗时与 P95 桶上界；重启和窗口缺失处不连线，不代表当前实时状态</title><path d="M40 20 V130 H580" className="pc-audit-chart-axis"/><text x="2" y="24">{top}ms</text><text x="15" y="134">0</text>{segments.map((segment,i)=><g key={`${segment[0].id}-${i}`}><path d={path(segment,'meanDurationMs')} className="pc-audit-chart-mean"/><path d={path(segment,'p95UpperMs')} className="pc-audit-chart-p95"/>{segment.map(p=><g key={p.id}><circle cx={x(p)} cy={y(p.meanDurationMs)} r="3" className="pc-audit-chart-mean-dot"/><circle cx={x(p)} cy={y(p.p95UpperMs)} r="3" className="pc-audit-chart-p95-dot"/></g>)}</g>)}<text x="40" y="156">{auditDisplayTime(new Date(minimum).toISOString(),offset)}</text><text x="580" y="156" textAnchor="end">{plot.length>1?auditDisplayTime(new Date(maximum).toISOString(),offset):''}</text></svg></div>}
    <div className="pc-audit-chart-legend"><span>● 平均耗时</span><span>P95 桶上界</span><details><summary title="直方图分位上界与留存范围">统计口径</summary><span>分位值为桶上界；慢请求每窗口最多20条。窗口未刷新前只在内存中，超过24小时的耗时按上限截取。</span></details></div>
    {(BigInt(latest.excludedCount)>0n||BigInt(latest.durationCappedCount)>0n||BigInt(latest.suppressedCount)>0n)&&<p role="status">最近窗口：未纳入统计 {latest.excludedCount} 条，耗时按上限截取 {latest.durationCappedCount} 条，未逐条留存慢请求 {latest.suppressedCount} 条。</p>}
  </section>;
}
