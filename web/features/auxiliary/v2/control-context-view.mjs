// The policy service is intentionally absent from this review. Drafts never supply runtime status.
export function renderPolicyStatus({scope,device,devices,known,esc,icon}){
 const names={all:'全站',security:'安防系统',light:'全站灯光',air:'空调',pump:'排水',dehumidifier:'除湿',heater:'采暖'};
 const categories=[
  {id:'alarms',label:'告警规则',icon:'alarm',show:scope==='all'&&devices.some(item=>item.type==='sensor')},
  {id:'equipment',label:'设备定时策略',icon:'clock',show:scope!=='security'&&devices.some(item=>['light','air','pump','fan','dehumidifier','heater'].includes(item.type))},
  {id:'linkages',label:'联动策略',icon:'layers',show:scope==='all'||scope!=='security'&&scope!=='light'},
  {id:'security',label:'安防与门禁策略',icon:'security',show:(scope==='all'||scope==='security')&&devices.some(item=>item.type==='door')}
 ].filter(item=>item.show);
 return `<div class="v2-policy-status"><span class="v2-policy-status-icon">${icon('clock')}</span><div><strong>策略执行反馈未接入</strong><p>尚无节点生效状态、执行回执和下次执行时间。</p></div></div>
  <div class="v2-policy-scope">${icon('devices')}<span>${esc(device?.name||names[scope]||'当前设备')}</span></div>
  ${device?`<dl class="v2-policy-facts"><div><dt>设备当前状态</dt><dd>${known?esc(device.value||'—'):'数据未知'}</dd></div><div><dt>设备当前模式</dt><dd>${known?esc(device.control?.mode||'—'):'数据未知'}</dd></div></dl>`:''}
  <dl class="v2-policy-facts"><div><dt>配置参考</dt><dd>R12 · 示例基线</dd></div><div><dt>节点实际生效</dt><dd>未接入</dd></div><div><dt>最近自动执行</dt><dd>未接入</dd></div><div><dt>下一次执行</dt><dd>未接入</dd></div></dl>
  <p class="v2-context-note">设备状态来自本页演示快照与人工模拟。配置草稿与启用意图不会改变此处的运行状态。</p>
  <div class="section-label">相关配置</div><div class="v2-related-policies">${categories.map(item=>`<div><span class="v2-policy-category-icon">${icon(item.icon)}</span><div><strong>${item.label}</strong><small>当前生效规则未接入</small></div><button class="link-button" data-review-route="${item.id}" data-review-device="${item.id==='equipment'?esc(device?.id||''):''}" data-review-type="${item.id==='equipment'&&!device&&scope!=='all'?esc(scope):''}">查看配置草稿 ${icon('arrow')}</button></div>`).join('')}</div>`;
}

export function renderOperationHistory(records,{esc,icon}){
 const labels={success:'模拟成功',failed:'模拟失败',unanswered:'结果未知',kept:'保持现状',skipped:'未执行'};
 return `<p class="v2-context-note">仅记录本页人工模拟，刷新后清空；最多保留60次操作，优先保留失败与未响应记录；待核查记录满额时暂停新的模拟操作。</p>${records.length?`<ol class="v2-operation-list">${records.map(record=>`<li><div class="v2-operation-heading"><strong>${esc(record.action)}</strong><time>${esc(record.time)}</time></div>${record.detail?`<p>${esc(record.detail)}</p>`:''}<div class="v2-operation-entries">${record.entries.map(entry=>`<div><span>${esc(entry.name)}</span><strong class="${entry.outcome==='success'?'is-success':entry.outcome==='kept'?'is-neutral':'is-unresolved'}">${labels[entry.outcome]||'结果未知'}</strong></div>`).join('')}</div><small>本页人工模拟${record.entries.some(entry=>entry.outcome==='unanswered')?' · 未响应设备的原状态保留':''}</small></li>`).join('')}</ol>`:`<div class="v2-operation-empty">${icon('list')}<strong>暂无本页操作</strong><p>执行门禁、灯光或所选设备的模拟操作后，可在这里核对结果。</p></div>`}`;
}
