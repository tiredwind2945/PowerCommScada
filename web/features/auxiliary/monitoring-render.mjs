const esc=value=>String(value??'').replace(/[&<>"']/g,c=>({'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;',"'":'&#39;'}[c]));
export function monitoringContextHTML(device){
  const m=device.specialized;if(!m)return '';
  const context=[m.controller&&`主机：${m.controller.name}`,m.circuit&&`回路：${m.circuit}`,m.zone&&`区域/防区：${m.zone.name}`].filter(Boolean);
  return context.length?`<small class="aux-monitoring-context">${esc(context.join(' / '))}</small>`:'';
}
export function monitoringDetailHTML(device,{showRelated=true}={}){
  const m=device.specialized;if(!m)return '';
  return `<section class="aux-monitoring-detail" aria-label="专用监视详情"><h3>${esc(m.label)}</h3>${monitoringContextHTML(device)}
    <p class="small muted">${esc(m.status)}</p>
    ${m.externalPending?`<p class="notice">${m.profileId==='camera'?'视频平台尚未接入，当前展示已采集的视频源监视信号。':'巡视平台尚未接入，当前展示已采集的设备与结果原值。'}</p>`:''}
    ${m.externalSystemId?`<p class="small muted">外部目录：${esc(m.externalSystemId)} / ${esc(m.externalObjectId)}</p>`:''}
    <div class="aux-monitoring-role-list">${m.roles.map(role=>`<section class="aux-monitoring-role" data-dom-key="monitoring-role:${esc(role.id)}"><div><strong>${esc(role.label)}${role.required?'（必需）':''}</strong><span>${esc(role.value)} ${esc(role.unit)}</span></div><p class="small muted">${esc(role.status)} · ${esc(role.quality)}</p>${role.configured?`<dl class="facts"><div><dt>源时间</dt><dd>${esc(role.sourceTime)}</dd></div><div><dt>接收时间</dt><dd>${esc(role.receivedTime)}</dd></div><div><dt>逻辑点</dt><dd>${esc(role.pointId||'未绑定')}</dd></div></dl>`:''}</section>`).join('')}</div>
    ${m.controller?`<div class="drawer-actions"><button class="button" data-device="${esc(m.controller.id)}">查看消防主机 · ${esc(m.controller.name)}</button></div>`:''}
    ${showRelated&&m.related.length?`<h4>关联视频 / 巡视设备</h4><div class="drawer-actions">${m.related.map(e=>`<button class="button" data-device="${esc(e.id)}">${esc(e.name)} · ${e.profileId==='camera'?'视频源':'巡视设备'}</button>`).join('')}</div>`:''}
  </section>`;
}
