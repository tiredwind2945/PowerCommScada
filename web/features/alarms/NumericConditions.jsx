import React from 'react';
import {integerKind} from './model.mjs';
export function NumericConditions({rule,disabled,typeLocked,onChange}){
 const integer=integerKind(rule.conditions[0].kind),prefix=integer?'integer':'analog';
 const update=(index,field,value)=>onChange('conditions',rule.conditions.map((item,i)=>i===index?{...item,[field]:value}:item));
 return <fieldset disabled={disabled} className="pc-alarm-events"><legend>同一点位数值组合</legend>
  <p>所有条件使用同一输入和品质。每项回差按整条规则的活动状态计算；不读取其他点，也不替代条件抑制。</p>
  <div className="pc-alarm-fields"><label><span>组合方式</span><select aria-label="组合方式" value={rule.combination} onChange={e=>onChange('combination',e.target.value)}><option value="all">全部满足（AND）</option><option value="any">任一满足（OR）</option></select></label>
  <label><span>来源数值类型</span><select aria-label="来源数值类型" disabled={typeLocked} value={integer?'integer':'analog'} onChange={e=>onChange('conditions',rule.conditions.map(item=>({...item,kind:e.target.value+(item.kind.endsWith('High')?'High':'Low')})))}><option value="analog">浮点</option><option value="integer">整数</option></select></label></div>
  {rule.conditions.map((item,index)=><div className="pc-alarm-fields" key={index}>
   <label><span>条件 {index+1}</span><select aria-label={`条件${index+1}方向`} value={item.kind} onChange={e=>update(index,'kind',e.target.value)}><option value={prefix+'High'}>大于等于阈值</option><option value={prefix+'Low'}>小于等于阈值</option></select></label>
   <label><span>阈值</span><input aria-label={`条件${index+1}阈值`} type="number" step="any" required value={item.threshold} onChange={e=>update(index,'threshold',e.target.value===''?'':Number(e.target.value))}/></label>
   <label><span>恢复回差</span><input aria-label={`条件${index+1}回差`} type="number" step="any" min="0" required value={item.hysteresis} onChange={e=>update(index,'hysteresis',e.target.value===''?'':Number(e.target.value))}/></label>
   <button type="button" disabled={rule.conditions.length<=2} onClick={()=>onChange('conditions',rule.conditions.filter((_,i)=>i!==index))}>删除条件 {index+1}</button>
  </div>)}
  <button type="button" disabled={rule.conditions.length>=8} onClick={()=>onChange('conditions',[...rule.conditions,{kind:prefix+'High',threshold:0,hysteresis:0}])}>添加条件</button>
 </fieldset>;
}
