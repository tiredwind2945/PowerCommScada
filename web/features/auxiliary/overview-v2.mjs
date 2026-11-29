// Presentation receives only the published projection; no fixture data or control inference.
export function overviewAlarmsKnown(devices,{alarmReady=false,alarmUncertain=false,uncertainAlarmDeviceIds,preview=false}={}){
  const uncertain=uncertainAlarmDeviceIds?devices.some(device=>uncertainAlarmDeviceIds.has(device.id)):alarmUncertain;
  return alarmReady&&!uncertain&&!preview;
}

export const overviewAbnormalCount=devices=>devices.filter(device=>device.activeAlarm||['warning','danger'].includes(device.status)).length;

export function overviewInventory(devices,snapshot){
  const unknown=devices.filter(d=>d.dataSummary ? !d.dataSummary.total||d.dataSummary.unknown>0 : snapshot?.summaryMode||d.status==='offline'||d.card?.sample.unknown||!d.readings?.length||d.readings.some(row=>!row.current)).length;
  return {total:devices.length,unknown,current:devices.length-unknown,alarmsKnown:overviewAlarmsKnown(devices,snapshot)};
}
export function renderOverviewV2({devices,snapshot,esc,statusBadge,deviceName,pending,alarmItem,map,scopeSwitch,environment,monitoring,canConfigure,canControl,renderCard}){
  const inventory=overviewInventory(devices,snapshot);
  const panel=(title,view,body,extra='')=>`<section class="panel v2-panel ${extra}"><div class="panel-head"><h2>${title}</h2><button class="link-button" data-view="${view}">查看全部</button></div><div class="v2-panel-body">${body}</div></section>`;
  const rows=(items,control=false)=>items.map(d=>`<article class="v2-device" data-dom-key="overview-device:${esc(d.id)}">${renderCard?`<div class="compact aux-runtime-compact">${renderCard(d)}</div>`:`<button class="v2-device-detail" data-device="${esc(d.id)}"><strong>${esc(deviceName(d))}</strong><small>${esc(d.room||'位置未配置')}</small>${statusBadge(d)}<span>${esc(d.value||'待读取')}</span></button>`}${control&&canControl?`<button class="button" data-device-control="${esc(d.id)}">控制 / 核查</button>`:''}</article>`).join('')||'<p class="empty">当前范围尚未配置设备</p>';
  const group=module=>devices.filter(d=>d.module===module);
  const equipment=devices.filter(d=>['water','power','general'].includes(d.module));
  return `<div class="v2-runtime-overview"><section class="panel v2-health" aria-label="运行概况"><strong>运行概况</strong>${inventory.total?'':'<span>尚未配置设备</span>'}<span data-health-total>配置设备 <b>${inventory.total}</b></span><span data-health-availability>数据可用率 <b>${inventory.total?Math.floor(inventory.current/inventory.total*1000)/10+'%':'—'}</b></span><span>数据可用 <b>${inventory.current}</b></span><span data-health-unknown>数据未知 <b>${inventory.unknown}</b></span><span data-health-abnormal>异常设备 <b>${inventory.alarmsKnown?overviewAbnormalCount(devices):'—'}</b></span><button class="link-button" data-view="alarms" data-health-pending ${inventory.alarmsKnown?'':'disabled'}>待确认告警 <b>${inventory.alarmsKnown?pending.length:'—'}</b></button><small>${snapshot.preview?'草稿预览 · 待发布':snapshot.summaryMode?'已发布工程 · 定期数据摘要':'已发布工程 · 实时点流'}</small></section><div class="v2-runtime-grid"><div class="v2-column">${panel('环境监测','environment',`<p class="small muted" data-overview-environment-total>共 ${group('environment').length} 台 · 总览最多显示 6 台，异常优先</p>${environment}`)}${panel('在线监测','equipment',monitoring)}${panel('消防系统','fire',rows(group('fire')))}</div><div class="v2-column v2-center"><section class="panel v2-map"><div class="panel-head"><h2>站区视图</h2>${scopeSwitch}${canConfigure?'<button class="button" data-action="config">工程配置</button>':''}</div><div class="station-view-body">${map}</div></section>${panel('待处理告警','alarms',!inventory.alarmsKnown?'<p class="empty">告警数据待同步，不能判定无告警</p>':pending.slice(0,6).map(alarmItem).join('')||'<p class="empty">当前无待确认告警</p>','v2-alarms')}</div><div class="v2-column">${panel('安防系统','security',rows(group('security')))}${panel('灯光模块','lighting',`<div class="v2-light-grid">${rows(group('lighting'),true)}</div>`,'v2-lights')}${panel('设备监控','equipment',rows(equipment,true))}</div></div></div>`;
}

export function overviewPriority(devices){const rank={danger:0,warning:1,offline:2,normal:3};return [...devices].sort((a,b)=>(rank[a.status]??2)-(rank[b.status]??2));}
