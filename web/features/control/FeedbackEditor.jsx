import React from 'react';
export function FeedbackEditor({target,editable,onChange}){
 const f=target.feedback;
 const patch=changes=>onChange({feedback:{...f,...changes}});
 return <fieldset className="pc-control-state" disabled={!editable}><legend>独立反馈核验</legend>
 <label><input type="checkbox" checked={!!f} disabled={!target.equipmentId} onChange={e=>onChange(e.target.checked?{feedback:{pointId:'',bindingId:'',sourceGeneration:'1',expectedValue:true,timeoutMillis:5000}}:{feedback:undefined})}/>等待独立反馈</label>
 <p>绑定同一设备的另一个布尔点。协议回执完成后等待新的实时增量；超时或断线按结果未知查证。反馈匹配仅表示点状态满足预期，不证明命令与设备动作的因果。</p>
 {f&&<div className="pc-control-fields"><label>反馈逻辑点 ID<input maxLength="64" value={f.pointId} onChange={e=>patch({pointId:e.target.value})}/></label><label>反馈来源绑定 ID<input maxLength="64" value={f.bindingId} onChange={e=>patch({bindingId:e.target.value})}/></label><label>反馈来源代次<input maxLength="20" value={f.sourceGeneration} onChange={e=>patch({sourceGeneration:e.target.value})}/></label><label>预期反馈<select value={String(f.expectedValue)} onChange={e=>patch({expectedValue:e.target.value==='true'})}><option value="true">true / 真</option><option value="false">false / 假</option></select></label><label>核验时限（毫秒）<input type="number" min="100" max="30000" value={f.timeoutMillis} onChange={e=>patch({timeoutMillis:Number(e.target.value)})}/></label></div>}
 </fieldset>;
}
