import React from 'react';
import {severityLabel} from '../alarms/model.mjs';
import {formatBeijingPointTime,qualityLabel} from '../data/model.mjs';
import {reportValue} from './client.mjs';

const statuses={
 valid:'有效',missing:'缺数',expired:'前值已超时',badQuality:'质量不合格',historyDisabled:'未启用历史',
 retainedGap:'历史已清理',partialRetainedGap:'部分历史已清理',live:'实时事件',replay:'恢复补发',activated:'告警发生',recovered:'告警恢复',
 acknowledged:'告警确认',recoveryGap:'恢复缺口',runtime:'既有运行记录',nonNumeric:'非数值量，不计算均值',
};
const statusLabel=value=>statuses[value]||value||'—';

function Evidence({row,kind,printing}){
 const counts=new Map();
 for(const hour of row.evidence?.hours||[])counts.set(hour.status,(counts.get(hour.status)||0)+1);
 const body=<>
  {row.retainedFrom&&<small>历史保留起点 {row.retainedFrom}</small>}
  {row.type==='soe'&&row.status==='retainedGap'&&row.evidence?.gapThrough&&<small>清理影响区间：{row.time} 至 {row.evidence.gapThrough}（不含终点）</small>}
  {row.sampleTime&&<small>取值时间 {row.sampleTime}</small>}
  {row.segment&&<small>分段 {row.segment}</small>}
  {row.configRevision&&<small>原修订 {row.configRevision}</small>}
  {row.source&&<small>来源 {row.source}</small>}
  {kind!=='soe'&&row.sourceTime&&<small>设备源时标 {formatBeijingPointTime(row.sourceTime)}</small>}
  {row.quality&&<small>质量 {qualityLabel(row.quality)}</small>}
  {counts.size>0&&<small>{[...counts].map(([status,count])=>`${statusLabel(status)} ${count} 格`).join('，')}</small>}
 </>;
 if(printing)return body;
 return <details>
  <summary>详情</summary>
  <small>点位编号 {row.pointId}</small>
  {body}
  {row.evidence&&<details><summary>原始证据</summary><pre>{JSON.stringify(row.evidence,null,2)}</pre></details>}
 </details>;
}

function reading(value,unit){
 const text=reportValue(value);
 return unit&&text!=='—'?`${text} ${unit}`:text;
}

const columns={
 hourly:[
  ['整点',row=>row.time],
  ['点位',row=>row.name||row.pointId],
  ['值 / 单位',row=>reading(row.value,row.unit)],
  ['取值状态',row=>statusLabel(row.status)],
 ],
 statistics:[
  ['点位',row=>row.name||row.pointId],
  ['日期 / 区间',row=>row.date==='total'?'区间汇总':row.date],
  ['均值',row=>reading(row.mean,row.unit)],
  ['最小值',row=><>{reading(row.minimum,row.unit)}{row.minimumTime&&<small>{row.minimumTime}</small>}</>],
  ['最大值',row=><>{reading(row.maximum,row.unit)}{row.maximumTime&&<small>{row.maximumTime}</small>}</>],
  ['有效 / 预期格数',row=><>{row.validSlots??0} / {row.expectedSlots??0}{row.retainedSlots>0&&<small>清理影响 {row.retainedSlots} 格</small>}{row.status!=='valid'&&<small>{statusLabel(row.status)}</small>}</>],
 ],
 alarms:[
  ['告警点位 / 规则',row=><>{row.name||row.pointId}{(row.evidence?.rule?.ruleId||row.evidence?.ruleId)&&<small>{row.evidence?.rule?.ruleId||row.evidence?.ruleId}</small>}</>],
  ['等级',row=>row.evidence?.rule?severityLabel(row.evidence.rule):'—'],
  ['告警状态',row=><>{statusLabel(row.status)}{row.origin&&<small>{statusLabel(row.origin)}</small>}</>],
  ['原接收时间',row=>row.time],
  ['处理时间',row=>row.evidence?.transition?.processedTime?formatBeijingPointTime(row.evidence.transition.processedTime):'—'],
 ],
 soe:[
  ['设备源时标',row=>formatBeijingPointTime(row.sourceTime)],
  ['接收时间',row=>row.time],
  ['点位',row=>row.name||row.pointId],
  ['事件值',row=>reading(row.value,row.unit)],
  ['事件来源 / 状态',row=>statusLabel(row.origin||row.status)],
 ],
};

export function ReportTable({rows,kind,printing=false}){
 const fields=columns[kind];
 return <table>
  <thead><tr>{fields.map(([label])=><th scope="col" key={label}>{label}</th>)}<th scope="col">证据</th></tr></thead>
  <tbody>{rows.map((row,index)=><tr key={index}>
   {fields.map(([label,render])=><td key={label}>{render(row)}</td>)}
   <td><Evidence row={row} kind={kind} printing={printing}/></td>
  </tr>)}</tbody>
 </table>;
}
