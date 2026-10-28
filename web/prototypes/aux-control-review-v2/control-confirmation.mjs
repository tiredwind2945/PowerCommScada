// Review-only confirmation. It does not grant authority or dispatch a command.
export function controlPlanFingerprint(plan,{siteId,outcome,offline,density}){
 return JSON.stringify({siteId,outcome,offline,density,action:plan.action,detail:plan.detail,
  rows:plan.rows.map(({device,expected,disposition,reason,known})=>({device,expected,disposition,reason,known}))});
}

export function renderControlConfirmation(plan,{siteName,esc,icon}){
 const count=kind=>plan.rows.filter(row=>row.disposition===kind).length;
 return `<section class="modal v2-control-confirmation" role="dialog" aria-modal="true" aria-labelledby="v2-control-confirm-title">
  <div class="modal-header"><h2 id="v2-control-confirm-title">确认${esc(plan.action)}</h2><button class="close" data-action="close" aria-label="取消操作">${icon('close')}</button></div>
  <div class="modal-body"><p class="v2-confirm-site"><strong>${esc(siteName)}</strong><span>本页模拟操作</span></p>
   <p class="v2-confirm-summary">执行 <b>${count('execute')}</b> 台 / 回路 · 保持 <b>${count('keep')}</b> · 不执行 <b>${count('skip')}</b></p>
   ${plan.detail?`<p class="v2-context-note">${esc(plan.detail)}</p>`:''}
   <div class="v2-confirm-targets"><table aria-label="本次操作影响范围"><thead><tr><th>设备 / 位置</th><th>当前状态</th><th>本次目标</th></tr></thead><tbody>${plan.rows.map(({device,expected,disposition,reason,known})=>`<tr><td><strong>${esc(device.name)}</strong><small>${esc(device.id.toUpperCase())} · ${device.floor}F · ${esc(device.room)}</small></td><td>${known?esc(device.value):'数据未知'}${known&&device.control?.mode?`<small>${esc(device.control.mode)}${Number.isFinite(device.control.target)?' / '+esc(device.control.target)+esc(device.control.targetUnit||'℃'):''}</small>`:''}</td><td><strong>${esc(expected)}</strong>${disposition!=='execute'?`<small>${esc(reason||'不发送动作')}</small>`:''}</td></tr>`).join('')}</tbody></table></div>
   <p class="v2-context-note">确认后按以上范围模拟执行。结果未知时，同设备后续操作将锁定并进入核查。</p>
  </div><div class="modal-footer"><button class="button" data-action="close">取消</button><button class="button primary" data-control-confirm>确认${esc(plan.action)}</button></div>
 </section>`;
}
