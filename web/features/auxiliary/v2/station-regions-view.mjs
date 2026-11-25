// HTML only. Actions reuse the review page's existing detail/control/incident paths.
export function renderRegionStatus(region,{esc},compact=false){
 const label=region.severity?(region.lastAlarm?'末次':'')+(region.severity==='danger'?'严重告警':'一般告警'):region.tone==='normal'?(region.membership==='monitored-object'?'量测有效':'正常'):region.tone==='unbound'?'未接入':region.tone==='pending'?'恢复待确认':'数据待同步';
 const title=region.primary?`${region.headline} · ${region.active.length}条发生中 · ${region.pending.length}条待确认`:region.headline;
 return `<span class="station-region-status ${region.tone}" title="${esc(title)}">${esc(compact&&region.severity?label.replace('告警',''):label)}</span>${region.unknown.length?`<span class="station-region-quality" title="${region.unknown.length}/${region.total}台设备数据未知">${region.unknown.length}未知</span>`:''}`;
}

export function renderStationRoomMarker(region,api){
 if(!region.position)return '';
 const {esc}=api,{x,y}=region.position,peak=region.peak;
 const humidity=region.humidityRange?`${Math.round(region.humidityRange[0])}–${Math.round(region.humidityRange[1])}%`:'';
 const reading=peak?`最高 ${peak.value}℃${peak.excess>0?' · 超'+peak.excess+'℃':''}`:region.sensors?'温湿度待同步':'无环境测点';
 return `<button class="station-room-marker ${region.tone} ${region.sensors?'':'no-environment'}" style="left:${x}%;top:${y}%" data-station-region="${esc(region.key)}" aria-label="查看${region.floor}层${esc(region.label)}区域，${esc(region.headline)}，${region.total}台设备，${region.unknown.length}台数据未知"><span class="station-room-title"><strong>${esc(region.label)}</strong>${renderRegionStatus(region,api,true)}</span><span class="station-room-readings"><span class="${peak?.excess>0?'text-amber':''}">${esc(reading)}</span>${humidity?`<small>${esc(humidity)}</small>`:''}</span></button>`;
}

function regionAlarmRows(region,api,limit=Infinity){
 const {esc,icon,getQuality,getStatus}=api;
 return region.records.slice(0,limit).map(alarm=>{
  const device=region.devices.find(device=>device.id===alarm.device);
  const known=getQuality(device).valid&&getStatus(device)!=='offline';
  return `<article class="station-region-alarm ${alarm.severity}"><span class="station-region-alarm-icon">${icon('alarm')}</span><div><strong>${esc(alarm.title)}</strong><small>${esc(device.name)} · ${esc(alarm.time||'时标待同步')}${!known?' · 末次记录':''}<span class="station-region-alarm-state"> · ${alarm.state==='active'?'发生中':'已恢复'} · ${alarm.ack?'已确认':'未确认'}${!known?' · 当前数据待同步':''}</span></small></div><div class="station-region-row-actions"><button class="link-button" data-incident-position="${esc(alarm.id)}">定位</button><button class="link-button" data-incident="${esc(alarm.id)}">判断与处理 ${icon('arrow')}</button></div></article>`;
 }).join('')||'<div class="station-region-empty">当前没有发生中或待确认的告警记录。</div>';
}

function regionDeviceRows(region,api){
 const {esc,icon,getQuality,getStatus,reading,canControl,canLocate,moduleLabel}=api;
 const priority=device=>region.businessAlarms.some(alarm=>alarm.device===device.id&&alarm.severity==='danger')?0:region.businessAlarms.some(alarm=>alarm.device===device.id)||['danger','warning'].includes(getStatus(device))?1:!getQuality(device).valid||getStatus(device)==='offline'?2:3;
 const devices=region.devices.slice().sort((a,b)=>priority(a)-priority(b)||a.name.localeCompare(b.name,'zh-CN'));
 return devices.map(device=>{
  const quality=getQuality(device),status=getStatus(device),known=quality.valid&&status!=='offline';
  const alarm=region.businessAlarms.find(alarm=>alarm.device===device.id);
  const tone=alarm?.severity||(['danger','warning'].includes(status)?status:!known?'unknown':'normal');
  return `<article class="station-region-device" data-region-device="${esc(device.id)}"><span class="station-region-device-icon">${icon(device.icon)}</span><div class="station-region-device-copy"><strong>${esc(device.name)}</strong><small>${esc(moduleLabel(device.module))} · ${device.floor}F / ${esc(device.room)}${!canLocate(device)?' · 位置待配置':''}</small><span><b>${known?esc(reading(device)):'当前数据待同步'}</b><small>质量 ${esc(quality.label)}${known?' · 源 '+esc(device.sourceTime?.match(/\d{2}:\d{2}:\d{2}/)?.[0]||'待同步'):''}</small></span></div><span class="station-region-device-status ${tone}">${alarm?esc((known?'':'末次 · ')+alarm.title):known?(status==='normal'?'正常':'设备异常'):'数据未知'}</span><div class="station-region-row-actions"><button class="link-button" data-station-device-locate="${esc(device.id)}" ${!canLocate(device)?'disabled title="区域或设备尚未在底图定位"':''}>定位</button>${canControl(device)?`<button class="link-button" data-station-control="${esc(device.id)}">去控制 ${icon('arrow')}</button>`:`<button class="link-button" data-device="${esc(device.id)}">详情 ${icon('arrow')}</button>`}</div></article>`;
 }).join('');
}

export function renderStationRegionWorkspace(region,catalog,tab,api){
 const {esc,icon,moduleLabel}=api;
 const children=region.kind==='building'?catalog.rooms:region.kind==='floor'?catalog.rooms.filter(room=>room.floor===region.floor):[];
 const modules=[...new Set(region.devices.map(device=>device.module))];
 const metrics=region.metrics.map(metric=>`<div class="station-region-metric ${metric.tone}"><span>${esc(metric.label)}</span><strong>${esc(metric.value)}<small>${esc(metric.unit)}</small></strong><small title="${esc(metric.detail)}">${esc(metric.detail)}</small></div>`).join('');
 const summary=`${children.length?`<section class="station-region-subareas"><h4>楼层与房间</h4><div>${children.map(child=>`<button data-station-region="${esc(child.key)}"><span>${child.floor}F · <strong>${esc(child.label)}</strong>${!child.position?'<small>区域位置待配置</small>':''}</span><span>${renderRegionStatus(child,api,true)}${icon('arrow')}</span></button>`).join('')}</div></section>`:''}${metrics?`<section class="station-region-environment"><h4>环境与关联量测 <small>仅汇总有效观测${region.sensors?' · 有效温度 '+region.validSensors+'/'+region.sensors+'台':''}</small></h4><div class="station-region-metrics">${metrics}</div></section>`:'<p class="station-region-no-environment">本区域未配置环境量测，未生成温湿度或气体读数。</p>'}<section class="station-region-events"><h4>区域告警 <button class="link-button" data-station-region-tab="alarms">查看全部 ${icon('arrow')}</button></h4>${regionAlarmRows(region,api,3)}</section><section class="station-region-systems"><h4>关联设备</h4>${modules.map(module=>`<button data-station-region-tab="devices">${esc(moduleLabel(module))}<span>${region.devices.filter(device=>device.module===module).length}台</span></button>`).join('')}</section>`;
 const empty=`<div class="station-region-unbound">${icon('pin')}<h4>该区域尚未绑定监测设备</h4><p>当前只能确认概念场景中的区域名称，无法判断环境或设备是否正常。</p><small>配置设备与区域归属后，才显示对应量测和告警。</small></div>`;
 return `<section class="station-region-workspace" aria-label="${esc(region.label)}区域详情" tabindex="-1"><header class="station-region-heading"><button class="link-button" data-station-region-back>${icon('arrow','station-back-arrow')}返回${['room','floor'].includes(region.kind)&&[1,2].includes(region.floor)?'楼层':'鸟瞰'}</button><div><small>${esc(region.path)}${region.membership==='monitored-object'?' / 监测对象关联':''}</small><h3>${esc(region.label)} ${renderRegionStatus(region,api)}</h3></div>${region.kind==='building'?`<div class="station-region-floor-links">${catalog.floors.filter(floor=>[1,2].includes(floor.floor)).map(floor=>`<button class="button" data-overview-scope="${floor.key}">查看 ${floor.floor}F</button>`).join('')}</div>`:''}</header>${region.total?`<div class="station-region-summary"><span>${region.membership==='monitored-object'?'关联测点':'区域设备'} <b>${region.total}</b>台</span><span>发生中 <b>${region.active.length}</b>条</span><span>待确认 <b>${region.pending.length}</b>条${region.recoveredPending.length?'（含已恢复'+region.recoveredPending.length+'条）':''}</span><span>数据有效 <b>${region.knownCount}/${region.total}</b>台</span>${region.unplaced.length?`<span>${region.unplaced.length}台位置待配置</span>`:''}</div>`:''}<div class="station-region-tabs" role="tablist" aria-label="区域详情内容">${[['summary','区域概况'],['devices','设备清单'],['alarms','告警记录']].map(([value,label])=>`<button role="tab" id="station-region-tab-${value}" data-station-region-tab="${value}" aria-selected="${tab===value}" aria-controls="station-region-content" tabindex="${tab===value?0:-1}">${label}</button>`).join('')}</div><div class="station-region-content" id="station-region-content" role="tabpanel" aria-labelledby="station-region-tab-${tab}" tabindex="0" data-dom-key="station-region:${esc(api.siteId)}:${esc(region.key)}:${tab}">${!region.total?empty:tab==='devices'?regionDeviceRows(region,api):tab==='alarms'?regionAlarmRows(region,api):summary}</div><footer>区域风险汇总全部已启用系统 · ${region.total?'有效观测源 '+esc(region.sourceTime):'监测未接入'}${region.membership==='monitored-object'?' · 安装位置见设备清单':''}</footer></section>`;
}
