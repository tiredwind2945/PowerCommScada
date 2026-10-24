import React,{useState} from 'react';
import {validatePoint} from '@powercomm/point-ui/model';

// SCADA creation intent only. Runtime source kind comes from the actual
// calculation configuration, never from this browser-side declaration.
export function UnboundPointEditor({value,onChange,onSave,onCancel,busy,canSave}) {
  const [failure,setFailure]=useState('');
  const change=next=>{setFailure('');onChange({...next,sourceKind:'unbound',inputs:[]});};
  return <form className="pc-point-editor" onSubmit={event=>{event.preventDefault();if(busy||!canSave)return;const error=validatePoint(value,{allowEmptyInputs:true,typeOptions:['single_point','analog']});setFailure(error);if(!error&&value.inputs.length===0)onSave(value);}}>
    <h3>新建未绑定逻辑点</h3>
    <p className="pc-point-hint">此步骤只保存逻辑点身份，不创建采集来源。保存后刷新草稿，再在计算配置中选择此点并定义 Boolean、int64 或 float64 计算；两次保存分别校验草稿版本。未配置计算前没有运行值。</p>
    <div className="pc-point-fields">
      <label htmlFor="unbound-point-id">逻辑点 ID<input id="unbound-point-id" value={value.id} required disabled={busy} maxLength={64} pattern="[A-Za-z0-9][A-Za-z0-9._:-]{0,63}" onChange={event=>change({...value,id:event.target.value})}/></label>
      <label htmlFor="unbound-point-name">名称<input id="unbound-point-name" value={value.name} required disabled={busy} maxLength={200} onChange={event=>change({...value,name:event.target.value})}/></label>
      <label htmlFor="unbound-point-type">点类型<select id="unbound-point-type" value={value.type} disabled={busy} onChange={event=>change({...value,type:event.target.value})}><option value="single_point">单点（Boolean）</option><option value="analog">模拟量（int64 / float64）</option></select></label>
      <label htmlFor="unbound-point-unit">单位（可空）<input id="unbound-point-unit" value={value.unit} disabled={busy} maxLength={32} onChange={event=>change({...value,unit:event.target.value})}/></label>
    </div>
    <p className="pc-point-hint">历史默认关闭，可在保存后通过点位编辑配置既有历史策略。</p>
    {failure&&<p role="alert" className="pc-point-error">{failure}</p>}
    <div className="pc-point-actions"><button type="submit" className="pc-point-button pc-point-primary" disabled={busy||!canSave}>保存未绑定点草稿</button><button type="button" className="pc-point-button" disabled={busy} onClick={onCancel}>取消</button></div>
  </form>;
}
