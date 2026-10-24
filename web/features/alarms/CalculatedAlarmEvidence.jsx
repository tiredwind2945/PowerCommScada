import React from 'react';
import {valueLabel,qualityLabel,formatPointTime} from '../data/model.mjs';
export function CalculatedAlarmEvidence({evidence}){
 if(!evidence)return null;
 return <details className="pc-alarm-calculation-evidence"><summary>计算证据 · {evidence.value===null?'无有效值':valueLabel(evidence.value)}</summary><p>{qualityLabel(evidence.quality)} · 计算时间 {formatPointTime(evidence.calculatedAt)}</p><small>固定定义 {evidence.definitionSha256}</small><small>计算执行代次 / 序号 {evidence.executionId} / {evidence.sequence}</small><small>传递依赖 {evidence.dependencies.join('、')}</small>{evidence.errorCode&&<p>{evidence.errorCode}</p>}{evidence.evidence.map(input=><p key={input.pointId}>{input.pointId} · 原值 {valueLabel(input.value)} · {qualityLabel(input.quality)}<br/>源时间 {formatPointTime(input.sourceTime)} · 接收时间 {formatPointTime(input.receivedTime)}<br/>{input.nodeId} / {input.streamId} · 代次 {input.sourceGeneration} · {input.evidenceKind==='snapshotBoundary'?'快照下一序号 '+input.nextSequence:'序号 '+input.sequence}</p>)}</details>;
}
