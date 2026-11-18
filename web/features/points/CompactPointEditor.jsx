import React, {useState} from 'react';
import {defaultInput, suggestPointUnits, validatePoint} from '@powercomm/point-ui/model';
import {maintenancePointTypeLabel,suggestedPointAddress} from './point-entry.mjs';

// Preserve the complete point definition; this form changes only the fields it shows.
export function CompactPointEditor({value,onChange,onSave,onCancel,onAdvanced,busy,canSave,editing=true,channelOptions=[],fixedChannelId,referenceName,localForward=false,automaticInsert=false,addressSuggestions}) {
  const [error,setError]=useState('');
  const [addressEdited,setAddressEdited]=useState(false);
  const input=value.inputs[0];
  const change=(key,next)=>{setError('');onChange({...value,[key]:next});};
  const changeInput=(key,next)=>{setError('');if(key==='ioa')setAddressEdited(true);onChange({...value,inputs:[{...input,[key]:next,...(key==='channelId'&&addressSuggestions&&!addressEdited?{ioa:suggestedPointAddress(addressSuggestions,next,value.type)}:{})}]});};
  const typeIds={counter:[15,37],single_point:[1,2,30],double_point:[3,4,31],analog:[9,10,11,12,13,14,21,34,35,36]};
  const chooseType=type=>{setError('');onChange({...value,type,inputs:[{...input,typeId:defaultInput(type).typeId,...(addressSuggestions&&!addressEdited?{ioa:suggestedPointAddress(addressSuggestions,input.channelId,type)}:{})}]});};
  const channel=channelOptions.find(channel=>channel.id===input.channelId);
  const fixedChannel=fixedChannelId||(channelOptions.length===1&&channel?.id===channelOptions[0].id);
  const unitSuggestions=suggestPointUnits(value);
  return <form className="ps-compact-point-editor" onSubmit={event=>{event.preventDefault();if(busy||!canSave)return;const failure=validatePoint(value,{allowEmptyInputs:editing,typeOptions:editing?undefined:['single_point','double_point','analog','counter']});setError(failure);if(!failure)onSave(value);}}>
    {referenceName&&<p className="ps-point-insert-context">{automaticInsert?`在“${referenceName}”之后插入，采集地址自动设为 ${input.ioa}；同类后续点采集地址顺延 1，请同步设备点表。`:`参考“${referenceName}”插入，已有采集地址保持不变。`}</p>}
    {fixedChannel?<p className="ps-point-channel-context">{channel?.name||'当前采集通道'}</p>:<label>采集通道<select value={input.channelId} required disabled={busy} onChange={event=>changeInput('channelId',event.target.value)}><option value="">选择通道</option>{!channel&&input.channelId&&<option value={input.channelId}>当前绑定通道（未在采集配置中）</option>}{channelOptions.map(channel=><option key={channel.id} value={channel.id}>{channel.name}</option>)}</select></label>}
    <label>点名称<input autoFocus value={value.name} maxLength={200} required disabled={busy} onChange={event=>change('name',event.target.value)} placeholder="例如：主变高压侧电压"/></label>
    <label>点类型{editing||automaticInsert?<input value={maintenancePointTypeLabel(value.type)} readOnly/>:<select value={value.type} disabled={busy} onChange={event=>chooseType(event.target.value)}><option value="single_point">单点遥信</option><option value="double_point">双点遥信</option><option value="analog">模拟量</option><option value="counter">累计量</option></select>}</label>
    {!automaticInsert&&<label>采集地址（IOA）<input type="number" min="0" max="16777215" step="1" required value={input.ioa} disabled={busy} onChange={event=>changeInput('ioa',event.target.value===''?'':Number(event.target.value))} placeholder="填写现场点表地址"/></label>}
    {(['analog','counter'].includes(value.type)||value.unit)&&<label>单位（选填）<input value={value.unit} maxLength={32} list="ps-point-units" disabled={busy} onChange={event=>change('unit',event.target.value)} placeholder="例如 kV"/><datalist id="ps-point-units">{[unitSuggestions.explicit,...unitSuggestions.candidates].filter(Boolean).map(unit=><option key={unit} value={unit}/>)}</datalist></label>}
    <details className="ps-point-protocol"><summary>协议设置<span>IEC 104 · TI {input.typeId}</span></summary><label>IEC 104 类型标识（TI）<select required value={input.typeId} disabled={busy} onChange={event=>changeInput('typeId',Number(event.target.value))}>{(typeIds[value.type]||[input.typeId]).map(id=><option key={id} value={id}>TI {id}</option>)}</select></label></details>
    {error&&<p className="eg-inline-alert" role="alert">{error}</p>}
    <div className="ps-compact-point-actions">{!localForward&&<button type="button" className="ps-point-more" disabled={busy} onClick={onAdvanced}>更多设置</button>}<button type="button" className="eg-button" disabled={busy} onClick={onCancel}>取消</button><button type="submit" className="eg-button primary" disabled={busy||!canSave}>{localForward?'保存并生效':'保存'}</button></div>
  </form>;
}
