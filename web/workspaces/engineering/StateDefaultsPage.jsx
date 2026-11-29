import React, {useState} from 'react';
import {validStateSemantics} from '../../shared/point-ui/model.mjs';

const defaults=[
 {category:'fault',label:'故障',falseText:'正常',trueText:'故障'},
 {category:'alarm',label:'告警',falseText:'正常',trueText:'告警'},
 {category:'disconnect',label:'断线',falseText:'未断线',trueText:'断线'},
 {category:'action',label:'动作',falseText:'未动作',trueText:'动作'},
 {category:'switch_position',label:'开关位置',falseText:'分',trueText:'合'}
];
export const stateCategoryLabel=category=>defaults.find(item=>item.category===category)?.label||category;
export function defaultStateRules(value) {
 return defaults.map(({label,...rule})=>({...rule,enabled:true,...(Array.isArray(value?.rules)?value.rules.find(item=>item.category===rule.category):undefined)}));
}
export function StateDefaultsPage({value,onReset,onDirty,onSave,busy,unknown,onReconcile,message,failure,children,applyPending}) {
 const [rules,setRules]=useState(()=>defaultStateRules(value)),[dirty,setDirty]=useState(false);
 const update=(category,patch)=>{setRules(current=>current.map(rule=>rule.category===category?{...rule,...patch}:rule));setDirty(true);onDirty?.(true);};
 const reset=()=>{setRules(defaultStateRules(value));setDirty(false);onDirty?.(false);onReset?.();};
 const supported=!value || value.schemaVersion===1&&Array.isArray(value.rules)&&value.rules.every(rule=>defaults.some(item=>item.category===rule.category))&&new Set(value.rules.map(rule=>rule.category)).size===value.rules.length;
 const valid=supported&&rules.every(rule=>validStateSemantics({schemaVersion:1,falseText:rule.falseText,trueText:rule.trueText,origin:'default',ruleVersion:'1-'+ 'a'.repeat(62),category:rule.category}));
 const locked=busy||unknown||applyPending;
 return <section className="state-defaults-page pc-module-body pc-module-body--inset" aria-label="状态含义预设">
  <section className="ps-card ps-state-editor" aria-labelledby="state-defaults-rules-title">
   <div className="ps-state-card-header"><h2 id="state-defaults-rules-title">新点默认值</h2><details className="ps-state-help"><summary>使用说明</summary><p>为新导入的单点设置 0 和 1 的显示文字。分类无法确定、命中冲突或已有人工设置时保留原值。此处不改变采集值、告警或转发。</p></details></div>
   <p className="ps-state-note">默认预设待现场核对。保存到草稿并发布后生效，已有点不会自动覆盖。</p>
   <div className="ps-map-table state-defaults-rules"><table><thead><tr><th scope="col">类别 / 启用</th><th scope="col">原始值 0 显示</th><th scope="col">原始值 1 显示</th></tr></thead><tbody>{rules.map(rule=>{const label=stateCategoryLabel(rule.category);return <tr key={rule.category}><th scope="row"><label className="ps-state-category"><input type="checkbox" aria-label={`启用${label}预设`} checked={rule.enabled} disabled={locked} onChange={event=>update(rule.category,{enabled:event.target.checked})}/><span>{label}</span></label></th>{['falseText','trueText'].map((field,index)=><td key={field} data-label={`原始值 ${index} 显示`}><input aria-label={`${label}原始值 ${index}`} value={rule[field]} maxLength={64} disabled={locked} onChange={event=>update(rule.category,{[field]:event.target.value})}/></td>)}</tr>;})}</tbody></table></div>
   {!supported?<p role="alert">当前预设包含此页面不支持的类别或版本，无法安全保存，请升级页面后再编辑。</p>:!valid&&<p role="alert">每个类别的 0 和 1 文字均须填写，且不超过 64 个字符、不能包含控制字符。</p>}
   {unknown&&<p className="ps-message ps-error" role="alert">原保存结果待核查，请先核查原保存操作。</p>}
   {message&&<p role={failure?'alert':'status'} className={failure?'ps-message ps-error':'ps-message'}>{message}</p>}
   <div className="ps-state-actions"><span>{dirty?'有未保存修改':null}</span><div>{dirty&&<button type="button" disabled={locked} onClick={reset}>放弃修改</button>}{unknown?<button type="button" disabled={busy||applyPending} onClick={onReconcile}>核查原保存操作</button>:<button className="pc-control pc-control--primary" type="button" disabled={locked||!dirty||!valid} onClick={()=>onSave({schemaVersion:1,rules})}>{busy?'保存中…':'保存预设到草稿'}</button>}</div></div>
  </section>{children}
 </section>;
}
