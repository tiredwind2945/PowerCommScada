import React from 'react';
export function ProtocolEditor({target,editable,onChange}){
 const p=target.protocolControl;
 const patch=changes=>onChange({protocolControl:{...p,...changes},enabled:false});
 const configure=()=>onChange({executionMode:'protocol',enabled:false,protocolControl:{schemaVersion:1,kind:'iec104Single',channelId:'',commonAddress:1,ioa:0,close:false,selectBeforeExecute:true}});
 return <fieldset className="pc-control-state" disabled={!editable}><legend>执行方式与命令地址</legend>
 <label>执行方式<select value={target.executionMode} onChange={e=>e.target.value==='protocol'?configure():onChange({executionMode:'simulation',protocolControl:undefined,enabled:false})}><option value="simulation">模拟执行器</option><option value="protocol">IEC104 单点命令</option></select></label>
 {target.executionMode==='protocol'&&<><p>协议控制默认关闭，须在授权隔离环境中显式启用。命令 IOA 需根据设备点表填写，不会从遥信地址推断；命令使用选择后执行。</p>
 {!p?<button type="button" onClick={configure}>配置命令地址</button>:<div className="pc-control-fields"><label>命令通道 ID<input value={p.channelId} maxLength="64" onChange={e=>patch({channelId:e.target.value})}/></label><label>公共地址<input type="number" min="1" max="65535" value={p.commonAddress} onChange={e=>patch({commonAddress:Number(e.target.value)})}/></label><label>命令 IOA<input type="number" min="0" max="16777215" value={p.ioa} onChange={e=>patch({ioa:Number(e.target.value)})}/></label><label>动作电平<select value={String(p.close)} onChange={e=>patch({close:e.target.value==='true'})}><option value="false">0 / 分</option><option value="true">1 / 合</option></select></label></div>}</>}
 </fieldset>;
}
