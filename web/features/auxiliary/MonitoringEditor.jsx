import React,{useState} from 'react';
import {monitoringProfiles,monitoringProfile,configureMonitoring,removeMonitoring,compatibleMonitoringSlot,validateMonitoringDirectory} from './monitoring.mjs';
import {newStableId} from '../equipment/model.mjs';

export function MonitoringEditor({device,directory,editable,onChange}){
  const [choice,setChoice]=useState(''),[message,setMessage]=useState('');
  const m=device.auxiliaryMonitoring,profile=monitoringProfile(m?.profileId),candidate=monitoringProfile(choice);
  const relatedCandidates=directory.equipment.filter(e=>e.stationId===device.stationId&&e.equipmentId!==device.equipmentId&&['camera','patrol'].includes(e.auxiliaryMonitoring?.profileId));
  const invalidRelated=(m?.relatedEquipmentIds||[]).filter(id=>!relatedCandidates.some(e=>e.equipmentId===id));
  const patch=change=>onChange({...device,configurationStatus:'pending',auxiliaryMonitoring:{...m,...change}});
  const issues=validateMonitoringDirectory({...directory,equipment:[...directory.equipment.filter(e=>e.equipmentId!==device.equipmentId),device]});
  function apply(){try{onChange(configureMonitoring(device,choice));setChoice('');setMessage('已应用到本地草稿。核对区域、角色与极性，再保存并发布。');}catch(error){setMessage(error.message);}}
  function signal(role,changes){
    const previous=m.signals.find(s=>s.role===role.id),next={role:role.id,...previous,...changes};
    if(!next.slotId){patch({signals:m.signals.filter(s=>s.role!==role.id)});return;}
    if(changes.activeValue===undefined&&Object.hasOwn(changes,'activeValue'))delete next.activeValue;
    patch({signals:[...m.signals.filter(s=>s.role!==role.id),next]});
  }
  function addSlot(role){
    const slotId=newStableId('slot'),slot={slotId,name:role.label,allowedPointTypes:[...role.types],unit:role.units[0],required:false};
    const next={role:role.id,slotId};
    onChange({...device,configurationStatus:'pending',slots:[...device.slots,slot],auxiliaryMonitoring:{...m,signals:[...m.signals.filter(s=>s.role!==role.id),next]}});
  }
  return <section className="pc-equipment-card pc-monitoring-editor" aria-label="辅控专用监视配置"><h4>专用监视与子系统关联</h4>
    <p>按实际点位明确配置状态语义。保存为草稿，发布后供运行页面读取。</p>
    <label>选择专业类型<select aria-label="选择专用监视类型" disabled={!editable} value={choice} onChange={e=>{setChoice(e.target.value);setMessage('');}}><option value="">选择类型查看角色</option>{monitoringProfiles.map(p=><option key={p.id} value={p.id}>{p.label}</option>)}</select></label>
    {candidate&&<div aria-label="专用监视类型预览"><p>{candidate.label}：{candidate.roles.map(r=>`${r.label}${r.required?'（必需）':''}`).join('、')}。</p><p>保留原设备、槽、绑定和属性；更换类型会清除原专用关联。布尔状态须逐项确认极性。</p><button type="button" disabled={!editable} onClick={apply}>应用监视类型到本地草稿</button></div>}
    {message&&<p role="status">{message}</p>}
    {profile&&<><p><strong>{profile.label} · 定义 v1</strong> · 业务模块由此类型确定</p><div className="pc-equipment-fields">
      <label>防火区域 / 安防防区<select aria-label="专用监视区域" disabled={!editable} value={m.zoneAreaId} onChange={e=>patch({zoneAreaId:e.target.value})}><option value="">尚未配置</option>{m.zoneAreaId&&!directory.areas.some(a=>a.areaId===m.zoneAreaId&&a.stationId===device.stationId)&&<option value={m.zoneAreaId}>原区域无效 · {m.zoneAreaId}</option>}{directory.areas.filter(a=>a.stationId===device.stationId).map(a=><option key={a.areaId} value={a.areaId}>{a.name} · {a.areaId}</option>)}</select></label>
      {profile.topology==='fireDevice'&&<><label>消防主机<select aria-label="消防主机" disabled={!editable} value={m.controllerEquipmentId} onChange={e=>patch({controllerEquipmentId:e.target.value})}><option value="">尚未配置</option>{m.controllerEquipmentId&&!directory.equipment.some(e=>e.equipmentId===m.controllerEquipmentId&&e.stationId===device.stationId&&e.auxiliaryMonitoring?.profileId==='fireController')&&<option value={m.controllerEquipmentId}>原主机无效 · {m.controllerEquipmentId}</option>}{directory.equipment.filter(e=>e.stationId===device.stationId&&e.equipmentId!==device.equipmentId&&e.auxiliaryMonitoring?.profileId==='fireController').map(e=><option key={e.equipmentId} value={e.equipmentId}>{e.name} · {e.equipmentId}</option>)}</select></label><label>回路标识<input aria-label="消防回路" disabled={!editable} maxLength="64" value={m.circuit} onChange={e=>patch({circuit:e.target.value})}/></label></>}
      <label>外部系统目录 ID<input aria-label="外部系统目录 ID" disabled={!editable} maxLength="64" value={m.externalSystemId} onChange={e=>patch({externalSystemId:e.target.value})}/></label>
      <label>外部对象目录 ID<input aria-label="外部对象目录 ID" disabled={!editable} maxLength="128" value={m.externalObjectId} onChange={e=>patch({externalObjectId:e.target.value})}/></label>
    </div><p className="pc-equipment-muted">外部标识用于资料对应，实际平台接口尚未接入。</p>
    <div className="pc-monitoring-roles">{profile.roles.map(role=>{
      const entry=m.signals.find(s=>s.role===role.id),bit=role.types.includes('single_point'),bound=entry&&device.pointBindings.some(b=>b.slotId===entry.slotId);
      return <fieldset key={role.id} disabled={!editable}><legend>{role.label}{role.required?' · 必需':''}</legend><div className="pc-equipment-fields"><label>使用设备槽<select aria-label={`${role.label}角色槽`} value={entry?.slotId||''} onChange={e=>signal(role,{slotId:e.target.value})}><option value="">未配置</option>{entry&&!device.slots.some(s=>s.slotId===entry.slotId&&compatibleMonitoringSlot(role,s))&&<option value={entry.slotId}>原槽无效 · {entry.slotId}</option>}{device.slots.filter(s=>compatibleMonitoringSlot(role,s)&&!m.signals.some(binding=>binding.role!==role.id&&binding.slotId===s.slotId)).map(s=><option key={s.slotId} value={s.slotId}>{s.name} · {s.slotId}</option>)}</select></label>
      {bit&&<label>{role.on}对应原始值<select aria-label={`${role.label}有效极性`} disabled={!entry} value={typeof entry?.activeValue==='boolean'?String(entry.activeValue):''} onChange={e=>signal(role,{activeValue:e.target.value===''?undefined:e.target.value==='true'})}><option value="">必须明确确认</option><option value="true">true（1）</option><option value="false">false（0）</option></select></label>}</div>
      <span>{entry?(bound?'已关联逻辑点，保存时由服务端核验':'槽尚未绑定逻辑点'):'未配置此角色'}</span> <button type="button" disabled={device.slots.length>=128||!!entry} onClick={()=>addSlot(role)}>新建此角色槽</button>
      </fieldset>;
    })}</div>
    {!['camera','patrol'].includes(profile.id)&&<fieldset disabled={!editable}><legend>关联视频 / 巡视设备（最多16项）</legend>{invalidRelated.map(id=><label className="pc-equipment-check" key={id}><input type="checkbox" checked onChange={()=>patch({relatedEquipmentIds:m.relatedEquipmentIds.filter(value=>value!==id)})}/>原关联不可用 · {id}（取消勾选可移除）</label>)}{relatedCandidates.map(e=><label className="pc-equipment-check" key={e.equipmentId}><input type="checkbox" checked={m.relatedEquipmentIds.includes(e.equipmentId)} disabled={!m.relatedEquipmentIds.includes(e.equipmentId)&&m.relatedEquipmentIds.length>=16} onChange={event=>patch({relatedEquipmentIds:event.target.checked?[...m.relatedEquipmentIds,e.equipmentId]:m.relatedEquipmentIds.filter(id=>id!==e.equipmentId)})}/>{e.name}</label>)}{!directory.equipment.some(e=>e.stationId===device.stationId&&['camera','patrol'].includes(e.auxiliaryMonitoring?.profileId))&&<p>先在本站建立视频源或巡视监视设备。</p>}</fieldset>}
    <p>消防、门禁、视频与巡视的专用操作需配置相应平台接口；此处配置监视与设备关联。</p>
    {issues.length>0&&<p role="status">目录待核对：{issues.join(' ')}</p>}
    <button type="button" disabled={!editable} onClick={()=>{try{onChange(removeMonitoring(device));setMessage('');}catch(error){setMessage(error.message);}}}>移除此设备专用监视配置</button>
    </>}
  </section>;
}
