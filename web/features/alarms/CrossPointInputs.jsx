import React from 'react';
import {ordinaryCombinationSource,sameAlarmTimingPolicy} from './model.mjs';
import {alarmConditionSummary} from './summary.mjs';
export function CrossPointInputs({rule,records,disabled,onChange}){
 const sources=records.filter(item=>item.enabled&&item.rule.ruleId!==rule.ruleId&&ordinaryCombinationSource(item.rule)&&sameAlarmTimingPolicy(rule,item.rule)&&(!rule.nodeId||item.rule.nodeId===rule.nodeId));
 function toggle(source,checked){
  const inputs=checked?[...rule.inputs,Object.fromEntries(['ruleId','pointId','bindingId','channelId'].map(key=>[key,source[key]]))]:rule.inputs.filter(ref=>ref.ruleId!==source.ruleId);
  onChange('inputs',inputs);
 }
 return <section aria-label="跨点组合条件"><h4>跨点组合条件（2～8项）</h4><label>组合方式<select aria-label="跨点组合方式" disabled={disabled} value={rule.combination} onChange={event=>onChange('combination',event.target.value)}><option value="all">全部满足 ALL</option><option value="any">任一满足 ANY</option></select></label>
 <p>选择同节点、相同计时策略且至少两个不同点的普通规则。各项保留原阈值、回差和延时；任一项不可信或仍在延时判定中，组合显示不确定。首项真实来源作为查询锚点；组合告警不触发设备动作。</p>
 <ul>{sources.map(({rule:source})=><li key={source.ruleId}><label><input type="checkbox" aria-label={`组合条件 ${source.ruleId}`} checked={rule.inputs.some(ref=>ref.ruleId===source.ruleId)} disabled={disabled||rule.inputs.length>=8&&!rule.inputs.some(ref=>ref.ruleId===source.ruleId)} onChange={event=>toggle(source,event.target.checked)}/>{source.ruleId} / {source.pointId}<small>{alarmConditionSummary(source)}</small></label></li>)}</ul>
 {rule.inputs.filter(ref=>!sources.some(item=>item.rule.ruleId===ref.ruleId)).map(ref=><p key={ref.ruleId}>{ref.ruleId} / {ref.pointId} · 来源待核对 <button type="button" disabled={disabled} onClick={()=>toggle(ref,false)}>移除引用</button></p>)}
 <p>已选 {rule.inputs.length} 项，涉及 {new Set(rule.inputs.map(ref=>ref.pointId)).size} 个点。</p></section>;
}
