import React from 'react';
import {valueLabel,qualityLabel,formatPointTime,exactPointTime,kindLabel} from '../data/model.mjs';
import {eventRoleLabel} from './equipment-events.mjs';

export function EquipmentEventRecord({sample,choices,revisionId,metadata,compact=false}){
  const e=sample.event;
  const facts=<dl className="facts">
    <div><dt>源时间</dt><dd title={exactPointTime(e.sourceTime)}>{formatPointTime(e.sourceTime)}<small>{exactPointTime(e.sourceTime)}</small></dd></div>
    <div><dt>接收时间</dt><dd title={exactPointTime(e.receivedTime)}>{formatPointTime(e.receivedTime)}<small>{exactPointTime(e.receivedTime)}</small></dd></div>
    <div><dt>原修订 / 来源</dt><dd>{e.effectiveConfigRevision}<small>{sample.nodeId} / {e.channelId} / {e.bindingId} / 代次 {e.sourceGeneration}</small></dd></div>
    <div><dt>事件身份</dt><dd>{e.eventId}<small>流 {sample.streamId} / 序号 {e.sequence}</small></dd></div>
    <div><dt>设备原生标识</dt><dd>{e.sourceEventId??'未提供'}<small>设备序号 {e.sourceSequence??'未提供'}</small></dd></div>
    <div><dt>原始品质位</dt><dd>{e.quality.raw?`${e.quality.raw.protocol} / ${e.quality.raw.bits}`:'未提供'}</dd></div>
  </dl>;
  return <><div><strong>{valueLabel(e.value)}</strong> <span>{kindLabel(e.value.kind)}</span> · {e.origin==='replay'?'补发记录':'在线原始记录'}</div>
    <p>{choices.map(choice=><span key={choice.slotId}>{choice.label} · {eventRoleLabel(sample,choice,revisionId,metadata)}<br/></span>)}当时质量：{qualityLabel(e.quality)}</p>
    {compact?<><p className="small aux-event-times">接收 {formatPointTime(e.receivedTime)}<br/>源 {formatPointTime(e.sourceTime)}</p><details><summary>查看原始来源与精确时标</summary>{facts}</details></>:facts}
  </>;
}
