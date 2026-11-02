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
export function StateDefaultsPage({value,onBack,onDirty,onSave,busy,unknown,onReconcile,message,failure,children,applyPending,inline=false}) {
 const [rules,setRules]=useState(()=>defaultStateRules(value)),[dirty,setDirty]=useState(false);
 const update=(category,patch)=>{setRules(current=>current.map(rule=>rule.category===category?{...rule,...patch}:rule));setDirty(true);onDirty(true);};
 const supported=!value || value.schemaVersion===1&&Array.isArray(value.rules)&&value.rules.every(rule=>defaults.some(item=>item.category===rule.category))&&new Set(value.rules.map(rule=>rule.category)).size===value.rules.length;
 const valid=supported&&rules.every(rule=>validStateSemantics({schemaVersion:1,falseText:rule.falseText,trueText:rule.trueText,origin:'default',ruleVersion:'1-'+ 'a'.repeat(62),category:rule.category}));
 return <div className="project-setup state-defaults-page">{inline?<p>为新导入的单点设置默认显示文字。分类规则无法确定、命中冲突或已有人工作业时保留原值或已有设置。</p>:<header className="ps-heading"><div><h1>状态含义预设</h1><p>为新导入的单点设置默认显示文字。分类规则无法确定、命中冲突或已有人工作业时保留原值或已有设置。</p></div></header>}
  <section className="ps-card"><p>默认预设待现场核对。修改保存到当前工程草稿，并随生成和发布生效；已有点不会自动覆盖，可在下方预览并选择应用。此处不改变采集值、告警或转发。</p>
   <div className="ps-map-table state-defaults-rules"><table><thead><tr><th>类别</th><th>启用</th><th>原始值 0 显示</th><th>原始值 1 显示</th></tr></thead><tbody>{rules.map(rule=><tr key={rule.category}><th scope="row">{defaults.find(item=>item.category===rule.category).label}</th><td><input type="checkbox" aria-label={`启用${defaults.find(item=>item.category===rule.category).label}预设`} checked={rule.enabled} disabled={busy||unknown||applyPending} onChange={event=>update(rule.category,{enabled:event.target.checked})}/></td>{['falseText','trueText'].map((field,index)=><td key={field}><input aria-label={`${defaults.find(item=>item.category===rule.category).label}原始值 ${index}`} value={rule[field]} maxLength={64} disabled={busy||unknown||applyPending} onChange={event=>update(rule.category,{[field]:event.target.value})}/></td>)}</tr>)}</tbody></table></div>
   {!supported?<p role="alert">当前预设包含此页面不支持的类别或版本，无法安全保存，请升级页面后再编辑。</p>:!valid&&<p role="alert">每个类别的 0 和 1 文字均须填写，且不超过 64 个字符、不能包含控制字符。</p>}
   {message&&<p role={failure?'alert':'status'} className={failure?'ps-message ps-error':'ps-message'}>{message}</p>}
   <div className="ps-semantic-pagination"><button className="ps-primary" type="button" disabled={busy||unknown||applyPending||!dirty||!valid} onClick={()=>onSave({schemaVersion:1,rules})}>保存预设到草稿</button><button type="button" disabled={busy||unknown||applyPending} onClick={onBack}>{inline?(dirty?'放弃未保存修改':'收起预设'):dirty?'放弃未保存修改并返回':'返回工程配置'}</button>{unknown&&<button type="button" disabled={busy} onClick={onReconcile}>核查原保存操作</button>}</div>
  </section>{children}</div>;
}
