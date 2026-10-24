import React from 'react';
import {validObservationMonoEvidence} from './model.mjs';
export function ObservationMonoEvidence({evidence}){
 if(!evidence)return null;if(!validObservationMonoEvidence(evidence))return <small>节点单调观测证据待核对</small>;
 const e=evidence,pending=e.pending;const elapsed=pending?(BigInt(e.monotonicNanos)-BigInt(pending.monotonicNanos))/1000000n:null;
 return <details className="pc-alarm-composite-evidence"><summary>节点原始观测计时证据</summary><small>{e.continuous?'连续区间':'区间不连续'} · {({valid:'来源有效',invalid:'来源无效',unknown:'来源未知'})[e.validity]} · {({normal:'条件正常',abnormal:'条件异常',indeterminate:'判定不确定'})[e.condition]}</small><small>原始流 {e.streamId} · 捕获 {e.captureId} · 单调代次 {e.monotonicEpoch}</small><small>原始序号 {e.rawSequence} · 单调时间 {e.monotonicNanos} ns · {e.recordKind}</small><small>{pending?`${pending.target?'待激活':'待恢复'}，已由原始观测证明 ${elapsed} ms`:'无待定计时'}；不以页面时间推进</small><small>最近栅栏 {e.lastFence.sequence} · {e.lastFence.monotonicNanos} ns</small>{e.operands.length>0&&<ul>{e.operands.map(v=><li key={v.ruleId}>{v.ruleId} · 指纹 {v.ruleFingerprint}</li>)}</ul>}<small>原始记录摘要 {e.recordSha256}</small></details>;
}
