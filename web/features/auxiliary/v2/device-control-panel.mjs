import {controlShortlist} from './control-usability.mjs';
import {renderControlMenu} from './control-context.mjs';
// Standalone review UI. Categories come from the current station's device directory.
export const DEVICE_CONTROL_TYPES = [
 {type:'air',label:'空调',icon:'air-conditioner'},
 {type:'fan',label:'风机',icon:'fan'},
 {type:'dehumidifier',label:'除湿',icon:'drop'},
 {type:'pump',label:'排水',icon:'drop'},
 {type:'heater',label:'采暖',icon:'environment'}
];

export function deviceControlGroups(devices,{includeAir=false,includeFan=false}={}){
 return DEVICE_CONTROL_TYPES.map(group=>({...group,devices:devices.filter(device=>device.type===group.type)}))
  .filter(group=>group.devices.length||includeAir&&group.type==='air'||includeFan&&group.type==='fan');
}

export function renderDeviceControlPanel({groups,activeType,selectedId,feedback,favorites=[],shortcuts,getStatus,getQuality,isBlocked=()=>false,production=false,canControl=false,canConfigure=false,runBusy=false,unconfiguredCount=0,esc,icon}){
 const group=groups.find(group=>group.type===activeType)||groups[0];
 if(!group)return '';
 const selected=group.devices.find(device=>device.id===selectedId)||group.devices[0];
 const showTabs=groups.length>1,titleId=`v2-equipment-title-${group.type}`,bodyId=`control-tabpanel-${group.type}`;
 const panelLabel=showTabs?'control-tab-'+group.type:titleId;
 const header=`<div class="panel-head v2-panel-header"><h2 id="${titleId}">${icon(production?group.icon:'devices')} ${production&&!showTabs?`全站${group.label}`:'设备控制'}</h2>${showTabs?`<div class="v2-equipment-tabs" role="tablist" aria-label="设备控制分类">${groups.map(item=>`<button type="button" role="tab" id="control-tab-${item.type}" aria-selected="${item.type===group.type}" aria-controls="${bodyId}" tabindex="${item.type===group.type?0:-1}" data-equipment-tab="${item.type}">${item.label}</button>`).join('')}</div>`:''}<div class="v2-header-meta"><button class="link-button" data-equipment-picker="${group.type}" aria-label="查看全部${group.label}设备" ${selected?'':'disabled'}>全部设备 ${icon('arrow')}</button>${production||!selected?'':renderControlMenu({label:'设备控制',scope:group.type,deviceId:selected.id,esc,icon})}</div></div>`;
 const panelStart=`<section class="panel v2-equipment-panel" data-station-control="${group.type}" data-dom-key="home-control:${group.type}" aria-labelledby="${titleId}">${header}`;
 if(!selected){
  const hint=unconfiguredCount?`本站 ${unconfiguredCount} 台环境设备尚未选择专用模板。`:`本站尚无已配置的${group.label}设备。`;
  return `${panelStart}<div class="v2-station-control-empty" id="${bodyId}" role="${showTabs?'tabpanel':'group'}" aria-labelledby="${panelLabel}"><strong title="${esc(hint)}">${group.label}设备待配置</strong>${canConfigure?`<button type="button" class="button" data-configure-control="${group.type}">配置${group.label}设备</button>`:'<span class="small muted">请由有设备建模权限的人员完成配置。</span>'}</div></section>`;
 }
 const quality=getQuality(selected),control=selected.control||{},known=quality.valid&&getStatus(selected)!=='offline';
 const writable=production?canControl&&known&&getStatus(selected)==='normal':known&&getStatus(selected)==='normal'&&control.writable===true;
 const on=['运行','开启'].includes(selected.value),manualRequired=selected.type==='pump'&&control.mode!=='手动';
 const disabled=runBusy||!writable||(!production&&manualRequired);
 const blocked=isBlocked(selected);
 const feedbackText=blocked?'结果未知 · 操作已锁定':!known?'数据待同步，暂不可控制':getStatus(selected)!=='normal'?'设备异常，请先核查状态':feedback||(control.writable!==true?'仅监视':manualRequired?'自动模式 · 调整为手动后可启停':'定时策略未接入');
 const showMode=!production||(known&&control.mode&&control.mode!=='待同步');
 const showSetpoint=Number.isFinite(control.target);
 const showLevel=selected.type==='pump';
 const status=device=>getStatus(device)==='offline'||!getQuality(device).valid?'状态未知':`${device.value||'待同步'}${getStatus(device)!=='normal'?' · 异常':''}`;
 const id=esc(selected.id);
 return `${panelStart}
  <div class="v2-equipment-body" id="${bodyId}" role="${showTabs?'tabpanel':'group'}" aria-labelledby="${panelLabel}">
   <div class="v2-equipment-list" role="group" aria-label="${group.label}设备选择">${(shortcuts||controlShortlist(group.devices,[...favorites,...group.devices.map(device=>device.id)],selected.id,4)).map(device=>`<button type="button" class="v2-equipment-device ${device.id===selected.id?'is-selected':''}" data-equipment-select="${esc(device.id)}" aria-pressed="${device.id===selected.id}" aria-label="选择${esc(device.name)}" title="${esc(device.name)} · ${device.floor??"—"}F · ${esc(device.room)}"><span class="v2-equipment-icon">${icon(group.icon)}</span><span class="v2-equipment-copy"><strong>${esc(device.name)}</strong><small>${device.id===selected.id?'当前 · ':favorites.includes(device.id)?'常用 · ':''}${device.floor??"—"}F</small></span><span class="v2-equipment-state ${getStatus(device)==='offline'?'is-unknown':['运行','开启'].includes(device.value)?'is-running':''}">${esc(status(device))}</span></button>`).join('')}</div>
   <div class="v2-equipment-selected" aria-label="所选设备的当前参数">
    <div class="v2-equipment-snapshot">
     <div class="v2-equipment-object">
      <div class="v2-equipment-target-name">${production?'':'<span>当前控制</span>'}<strong title="${esc(selected.name)}">${esc(selected.name)}</strong></div>
      ${showMode||showSetpoint||showLevel?`<div class="v2-equipment-target-params">
       ${showMode?`<span>模式 ${known?esc(control.mode||'—'):'待同步'}</span>`:''}
       ${showSetpoint?`<span>设定 ${known?esc(control.target)+' '+esc(control.targetUnit||'℃'):'—'}</span>`:''}
       ${showLevel?`<span>同区水位 ${known&&selected.waterLevel?.valid?esc(selected.waterLevel.value)+' '+esc(selected.waterLevel.unit):'—'}</span>`:''}
      </div>`:''}
     </div>
     <button type="button" class="link-button" data-device="${id}">设备详情 ${icon('arrow')}</button>
    </div>
    <div class="v2-equipment-actions">${blocked?`<button type="button" class="v2-control-button v2-pending-control" data-pending-device="${id}" aria-label="核查${esc(selected.name)}上次操作">核查上次操作</button>`:`<button type="button" class="v2-control-button is-on" data-device-control="${id}" data-equipment-run="${id}" data-run-value="on" aria-label="启动${esc(selected.name)}" ${disabled||!production&&on?'disabled':''}>启动</button><button type="button" class="v2-control-button is-off" data-device-control="${id}" data-equipment-run="${id}" data-run-value="off" aria-label="停止${esc(selected.name)}" ${disabled||!production&&!on?'disabled':''}>停止</button><button type="button" class="v2-control-button v2-equipment-apply" data-device-control="${id}" data-equipment-adjust="${id}" aria-label="调整${esc(selected.name)}参数" ${!writable||!production&&!control.modes?.length&&!Number.isFinite(control.target)?'disabled':''}>调整参数</button>`}</div>
   </div>
  </div>
  ${production?'':`<div class="v2-equipment-feedback"><button class="v2-policy-link" data-control-mode="${id}">${known?esc(selected.controlSource||'设备快照'):'待同步'} · ${known?esc(control.mode||'—'):'模式未知'} ${icon('arrow')}</button><span role="status" aria-live="polite" class="${blocked||feedback?.includes('未响应')?'is-unresolved':''}" title="${esc(feedbackText)}">${esc(feedbackText)}</span>${feedback?`<button class="link-button" data-operation-history="${group.type}" data-runtime-device="${id}" aria-label="查看所选设备本页操作记录">${icon('arrow')}</button>`:''}</div>`}
 </section>`;
}
