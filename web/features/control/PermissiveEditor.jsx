import React from 'react';
import {permissiveLabels} from './model.mjs';
export function PermissiveEditor({target,editable,onChange}){
 const values=target.permissives||[];
 const patch=(index,changes)=>onChange({permissives:values.map((p,i)=>i===index?{...p,...changes}:p)});
 return <fieldset disabled={!editable} className="pc-control-state"><legend>设备控制许可条件</legend>
  <p>所有条件均满足才允许执行。绑定同一设备、同一节点的布尔点，并按实际极性选择允许值；未配置表示没有附加闭锁。</p>
  {values.map((p,index)=><div key={index} className="pc-control-fields">
   <label>条件角色<select value={p.role} onChange={e=>patch(index,{role:e.target.value})}>{Object.entries(permissiveLabels).map(([key,label])=><option key={key} value={key}>{label}</option>)}</select></label>
   <label>条件逻辑点 ID<input maxLength="64" value={p.pointId} onChange={e=>patch(index,{pointId:e.target.value})}/></label>
   <label>条件来源绑定 ID<input maxLength="64" value={p.bindingId} onChange={e=>patch(index,{bindingId:e.target.value})}/></label>
   <label>条件来源代次<input maxLength="20" value={p.sourceGeneration} onChange={e=>patch(index,{sourceGeneration:e.target.value})}/></label>
   <label>允许执行时的值<select value={String(p.expectedValue)} onChange={e=>patch(index,{expectedValue:e.target.value==='true'})}><option value="true">true / 真</option><option value="false">false / 假</option></select></label>
   <button type="button" onClick={()=>onChange({permissives:values.filter((_,i)=>i!==index)})}>移除此条件</button>
  </div>)}
  <button type="button" disabled={values.length>=4||!target.equipmentId} onClick={()=>{const role=Object.keys(permissiveLabels).find(role=>!values.some(p=>p.role===role))||'permit';onChange({permissives:[...values,{role,pointId:'',bindingId:'',sourceGeneration:'1',expectedValue:['remote','permit'].includes(role)}]});}}>添加许可条件</button>
 </fieldset>;
}
