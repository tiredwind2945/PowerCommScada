// Standalone review UI. Categories come from the current station's device directory.
export const DEVICE_CONTROL_TYPES = [
 {type:'air',label:'空调',icon:'air-conditioner'},
 {type:'dehumidifier',label:'除湿',icon:'drop'},
 {type:'pump',label:'排水',icon:'drop'},
 {type:'heater',label:'采暖',icon:'environment'}
];

export function deviceControlGroups(devices){
 return DEVICE_CONTROL_TYPES.map(group=>({...group,devices:devices.filter(device=>device.type===group.type)})).filter(group=>group.devices.length);
}

export function renderDeviceControlPanel({groups,activeType,selectedId,feedback,getStatus,getQuality,esc,icon}){
 const group=groups.find(group=>group.type===activeType)||groups[0];
 if(!group)return '';
 const selected=group.devices.find(device=>device.id===selectedId)||group.devices[0];
 const quality=getQuality(selected),control=selected.control||{},known=quality.valid&&getStatus(selected)!=='offline';
 const writable=known&&getStatus(selected)==='normal'&&control.writable===true;
 const on=['运行','开启'].includes(selected.value),manualRequired=selected.type==='pump'&&control.mode!=='手动';
 const disabled=!writable||manualRequired;
 const status=device=>getStatus(device)==='offline'||!getQuality(device).valid?'状态未知':`${device.value||'待同步'}${getStatus(device)!=='normal'?' · 异常':''}`;
 const id=esc(selected.id);
 return `<section class="panel v2-equipment-panel" aria-labelledby="v2-equipment-title">
  <div class="panel-head v2-panel-header"><h2 id="v2-equipment-title">${icon('devices')} 设备控制</h2><button class="link-button" data-review-route="equipment" data-review-device="${id}">策略设置 ${icon('arrow')}</button></div>
  <div class="v2-equipment-tabs" role="tablist" aria-label="设备控制分类">${groups.map(item=>`<button type="button" role="tab" id="control-tab-${item.type}" aria-selected="${item.type===group.type}" aria-controls="control-tabpanel" tabindex="${item.type===group.type?0:-1}" data-equipment-tab="${item.type}">${item.label}</button>`).join('')}</div>
  <div class="v2-equipment-body" id="control-tabpanel" role="tabpanel" aria-labelledby="control-tab-${group.type}">
   <div class="v2-equipment-list" role="group" aria-label="${group.label}设备选择">${group.devices.map(device=>`<button type="button" class="v2-equipment-device ${device.id===selected.id?'is-selected':''}" data-equipment-select="${esc(device.id)}" aria-pressed="${device.id===selected.id}" aria-label="选择${esc(device.name)}"><span class="v2-equipment-icon">${icon(group.icon)}</span><span class="v2-equipment-copy"><strong>${esc(device.name)}</strong><small>${device.floor}F · ${esc(device.room)}</small></span><span class="v2-equipment-state ${getStatus(device)==='offline'?'is-unknown':['运行','开启'].includes(device.value)?'is-running':''}">${esc(status(device))}</span></button>`).join('')}</div>
   <form class="v2-equipment-editor" data-equipment-settings="${id}">
    <div class="v2-equipment-context"><span>${esc(selected.name)}${!known?' · '+esc(quality.label):''}</span><button type="button" class="link-button" data-device="${id}">设备详情 ${icon('arrow')}</button></div>
    <div class="v2-equipment-fields">
     ${control.modes?.length?`<label>模式<select name="mode" aria-label="${esc(selected.name)}模式" ${!writable?'disabled':''}>${control.modes.map(mode=>`<option value="${esc(mode)}" ${mode===control.mode?'selected':''}>${esc(mode)}</option>`).join('')}</select></label>`:''}
     ${Number.isFinite(control.target)?`<label>设定<span class="v2-equipment-target"><input type="number" name="target" aria-label="${esc(selected.name)}设定值" min="${control.minimum}" max="${control.maximum}" step="1" value="${control.target}" ${!writable?'disabled':''}><span>${esc(control.targetUnit||'℃')}</span></span></label>`:''}
     ${selected.type==='pump'?`<span class="v2-equipment-waterlevel">水位 <strong>${known&&selected.waterLevel?.valid?esc(selected.waterLevel.value)+' '+esc(selected.waterLevel.unit):'—'}</strong></span>`:''}
    </div>
    <div class="v2-equipment-actions"><button type="button" class="v2-control-button is-on" data-equipment-run="${id}" data-run-value="on" ${disabled||on?'disabled':''}>启动</button><button type="button" class="v2-control-button is-off" data-equipment-run="${id}" data-run-value="off" ${disabled||!on?'disabled':''}>停止</button>${control.modes?.length||Number.isFinite(control.target)?`<button type="submit" class="v2-control-button v2-equipment-apply" ${!writable?'disabled':''}>应用设置</button>`:''}</div>
   </form>
  </div>
  <div class="v2-equipment-feedback" role="status" aria-live="polite">${esc(!known?'数据待同步，暂不可控制':getStatus(selected)!=='normal'?'设备异常，请先核查状态':feedback||(control.writable!==true?'仅监视':manualRequired?'自动运行 · 切换手动并应用后可启停':'操作仅作用于所选设备'))}</div>
 </section>`;
}
