import {types,modules,scenarioNames,scenarioFor,reviewFindings} from './review-data.mjs';
import {renderDeviceVisual,motionDescriptions} from './device-visuals.mjs';
const $=s=>document.querySelector(s),assets='../aux-control-review/assets/',esc=v=>String(v??'').replace(/[&<>"']/g,c=>({'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;',"'":'&#39;'}[c]));
const icon=name=>`<img src="${assets+name}.svg" alt="" aria-hidden="true">`;
const moduleName=id=>modules.find(m=>m.id===id)?.label||id;
const state={view:'gallery',module:'all',search:'',size:'standard',scenario:'normal',matrix:'air',selected:null,overrides:{},reviews:{}};
const storageKey='powercomm.device-cards-review.v1';
try{const saved=JSON.parse(localStorage.getItem(storageKey)||'{}');if(saved&&typeof saved==='object')for(const type of types){const item=saved[type.id];if(item&&['pending','approved','adjust'].includes(item.status)&&typeof item.note==='string')state.reviews[type.id]={status:item.status,note:item.note.slice(0,5000)};}}catch{}
function notify(message){$('#toast').textContent=message;$('#toast').classList.add('show');clearTimeout(notify.timer);notify.timer=setTimeout(()=>$('#toast').classList.remove('show'),2800);}
function sample(type,scenario=state.scenario){const result=scenarioFor(type,scenario);if(scenario==='normal')Object.assign(result.values,state.overrides[type.id]||{});return result;}
function displayValue(value){return typeof value==='number'?String(Number(value.toFixed(2))):String(value??'—');}
function renderCard(type,scenario=state.scenario,{interactive=true}={}){
 const s=sample(type,scenario),role=id=>type.roles.find(r=>r.id===id),raw=id=>s.unknown?null:s.values[id];
 const number=(id,css='')=>{const r=role(id),value=raw(id),shown=type.id==='sensor'&&id==='temperature'&&typeof value==='number'?Number(value.toFixed(1)):value;return `<strong class="reading ${css}" title="${esc(r?.name)}：${esc(value===null?'当前未知':displayValue(value)+(r?.unit||''))}">${esc(displayValue(shown))}<small>${esc(r?.unit)}</small></strong>`;};
 const binary=id=>{const r=role(id);return raw(id)===null?(r?.bound?'未知':'未绑定'):raw(id)?r?.on:r?.off;};
 const text=(value,css='')=>`<strong class="reading text ${css}">${esc(value)}</strong>`;
 const detail=(label,value)=>`<span>${esc(label)}<b>${esc(value)}</b></span>`;
 const faultFeedback=!s.unknown&&s.values.fault===true;
 let content='',kind='';
 switch(type.id){
  case'air':content=`<div class="reading-row">${number('setpoint')}<span class="operating-note">${esc(binary('running'))}</span></div><div class="subreading">${faultFeedback?'设备故障':detail('电流',raw('current')===null?'—':displayValue(raw('current'))+'A')}<span class="standard-only unbound-text">室温未绑定</span></div>`;break;
  case'fan':content=`${text(binary('running'))}<div class="subreading">${faultFeedback?'设备故障':esc(binary('auto'))}<span class="standard-only">${faultFeedback?esc(binary('auto')):esc(binary('fault'))}</span></div>`;break;
  case'sensor':content=`<div class="dual-readings"><div><span class="reading-label">温度</span>${number('temperature')}</div><div><span class="reading-label">湿度</span>${number('humidity')}</div></div><div class="subreading${faultFeedback?'':' standard-only'}">${esc(faultFeedback?'设备故障':s.tone==='warning'?'温度越限 · 上限32℃':'温度上限 32℃ · 湿度上限 75%')}</div>`;break;
  case'water':content=`${text(faultFeedback?'设备故障':binary('alarm'))}<div class="subreading">${esc(s.unknown?'状态未知':s.values.alarm?'请检查探测区域':'水浸探测')}<span class="standard-only">${esc(binary('fault'))}</span></div>`;break;
  case'smoke':content=`${text(faultFeedback?'设备故障':binary('alarm'))}<div class="subreading">${esc(binary('fault'))}<span class="standard-only">烟雾报警反馈</span></div>`;break;
  case'manual':content=`${text(faultFeedback?'设备故障':binary('alarm'))}<div class="subreading">${esc(binary('fault'))}<span class="standard-only">人工触发反馈</span></div>`;break;
  case'door':content=`${text(binary('open'))}<div class="subreading">${esc(s.unknown?'状态未知':s.values.tamper?'防拆报警':s.values.timeout?'开启超时':'未超时')}<span class="standard-only">${esc(binary('tamper'))}</span></div>`;break;
  case'infrared':content=`${text(faultFeedback?'设备故障':binary('alarm'))}<div class="subreading">${esc(binary('armed'))}<span class="standard-only">${esc(binary('fault'))}</span></div>`;break;
  case'light':content=`${text(binary('state'))}<div class="subreading">${faultFeedback?'设备故障':esc(binary('auto'))+detail('电流',raw('current')===null?'—':displayValue(raw('current'))+'A')}</div>`;break;
  case'pump':content=`${text(binary('running'))}<div class="subreading">${faultFeedback?'设备故障':esc(binary('auto'))+detail('电流',raw('current')===null?'—':displayValue(raw('current'))+'A')}</div><span class="standard-only unbound-text">关联液位未绑定</span>`;break;
  case'level':content=`${number('level')}<div class="subreading">${esc(s.unknown?'液位状态未知':faultFeedback?'设备故障':s.values.high?'高水位报警':s.values.low?'低水位报警':'未达高位')}<span class="standard-only">高位 1.20m</span></div>${s.unknown?'':`<meter class="mini-progress" min="0" max="2" value="${s.values.level}" aria-label="示例液位量程0至2米">${s.values.level}m</meter>`}`;break;
  case'sf6':kind='gas';content=`${number('concentration')}<div class="subreading">${faultFeedback?'设备故障':detail('氧气',raw('oxygen')===null?'—':displayValue(raw('oxygen'))+'%')}<span class="standard-only">SF₆ 上限1000ppm</span></div>`;break;
  case'pd':content=`${number('discharge')}<div class="subreading">${faultFeedback?'设备故障':'上限 50pC'}<span class="standard-only">${faultFeedback?'':esc(binary('fault'))}</span></div>`;break;
  case'oil':content=`${number('temperature')}<div class="subreading">${faultFeedback?'设备故障':'上限 85℃'}<span class="standard-only">${faultFeedback?'':esc(binary('fault'))}</span></div>`;break;
  case'ups':kind='ups';content=`<div class="dual-readings"><div><span class="reading-label">输出电压</span>${number('outputVoltage')}</div><div><span class="reading-label">负载率</span>${number('load')}</div></div><div class="aux-metrics">${detail('输入',raw('inputVoltage')===null?'—':displayValue(raw('inputVoltage'))+'V')}${detail('电池',raw('batteryVoltage')===null?'—':displayValue(raw('batteryVoltage'))+'V')}</div><div class="subreading">${faultFeedback?'设备故障':esc(binary('bypass'))}<span class="standard-only unbound-text">模式未绑定</span></div>`;break;
  default:content=`${number('primary')}<div class="subreading">按绑定角色显示</div>`;
 }
 const healthIcon=({normal:'check',warning:'warning',danger:'alarm',unknown:'offline'})[s.tone];
 const tooltip=[type.device,`示例状态：${s.status}`,type.main,...type.roles.map(r=>`${r.name}：${!r.bound?'未绑定':s.unknown?'当前未知':r.type==='singlePoint'?s.values[r.id]?r.on:r.off:displayValue(s.values[r.id])+r.unit}`),`图标动效：${motionDescriptions[type.id]}`].join('\n');
 const tag=interactive?'button':'div';
 const wide=['sensor','sf6','ups'].includes(type.id),compactHeading=['air','sensor','sf6','pd','oil','ups','generic'].includes(type.id);
 return `<${tag} class="device-card" data-type="${type.id}" data-tone="${s.tone}" data-layout="${wide?'wide':'regular'}" data-compact-layout="${compactHeading?'heading':'inline'}" ${interactive?`aria-label="查看${esc(type.name)}卡片定义"`:''} title="${esc(tooltip)}"><div class="card-heading"><img class="health-icon" src="${assets+healthIcon}.svg" alt="${esc(s.status)}"><span class="device-name" title="${esc(type.device)}">${esc(type.short)}</span></div><div class="card-content ${kind}">${content}</div>${renderDeviceVisual(type,s)}<div class="card-footer"><span>${esc(type.location)}</span><span>${esc(s.tone==='normal'?'数据有效':s.status)}</span></div></${tag}>`;
}
function reviewStatus(id){const r=state.reviews[id];return {key:r?.status||'pending',label:({pending:'待评审',approved:'认可',adjust:'需调整'})[r?.status||'pending']};}
function renderFilters(){
 $('#module-filters').innerHTML=modules.map(m=>`<button data-module="${m.id}" aria-pressed="${m.id===state.module}">${esc(m.label)}<small>${m.id==='all'?types.length:types.filter(t=>t.module===m.id).length}</small></button>`).join('');
}
function renderGallery(){
 const visible=types.filter(t=>(state.module==='all'||state.module===t.module)&&(!state.search||[t.name,t.device,t.required,t.optional].join(' ').toLowerCase().includes(state.search.toLowerCase())));
 $('#card-grid').className='card-grid'+(state.size==='compact'?' compact':'');
 $('#card-grid').innerHTML=visible.map((t,i)=>{const r=reviewStatus(t.id),s=sample(t);return `<section class="specimen"><div class="specimen-heading">${icon(t.icon)}<h2>${esc(t.name)}</h2>${r.key!=='pending'?'<span class="review-dot" title="已记录评审意见"></span>':''}<small>${t.count?t.count+'台':'兜底'}</small></div>${renderCard(t)}<p class="specimen-caption"><strong>${esc(t.main)}</strong><br>${esc(s.message||t.secondary)}</p><button class="specimen-review-link" data-open="${t.id}">点位定义与评审意见</button></section>`;}).join('');
 $('#empty-state').hidden=visible.length>0;
 $('#result-count').textContent=`${visible.length} 类 · ${state.size==='compact'?'112 × 72px 窄卡实测':'模块卡片 177px'}`;
 document.querySelectorAll('[data-size]').forEach(b=>b.setAttribute('aria-pressed',b.dataset.size===state.size));
 renderFilters();
}
function renderInventory(){
 $('#inventory-view').innerHTML=`<section class="paper"><h2>首期范围：15类专属卡片＋1类通用兜底</h2><p>以现有33台设备、98个测点为准。SF₆、局放、油温、液位虽然目前都归在通用量测类型中，卡片应按设备语义拆开。设备数量不包含兜底示例；可选字段缺失时不补造数据。</p></section><div class="table-wrap"><table><thead><tr><th>设备类型 / 模块</th><th>现有台数</th><th>总览主值</th><th>必选角色 / 选配角色</th><th>现有缺口与边界</th><th>评审</th></tr></thead><tbody>${types.map(t=>{const r=reviewStatus(t.id);return `<tr><td><button class="text-link" data-open="${t.id}"><strong>${esc(t.name)}</strong></button><small>${esc(moduleName(t.module))}</small></td><td class="count-cell">${t.count||'—'}</td><td>${esc(t.main)}<small>${esc(t.secondary)}</small></td><td>${esc(t.required)}<small>选配：${esc(t.optional)}</small></td><td>${esc(t.gap)}<small>${esc(t.controls)}</small></td><td><span class="review-status ${r.key}">${r.label}</span></td></tr>`;}).join('')}</tbody></table></div>`;
}
function matrixExplanation(type,scenario){const s=sample(type,scenario);return s.message||({normal:'已绑定关键点有效。无已知异常，主值与工作状态分别表达。',stopped:'停止／关闭不自动构成告警。',alarm:'报警由明确角色或配置阈值触发，保留设备特定含义。',fault:'明确故障或防拆信号，红底配报警图标；不由停止推断。',offline:'当前主值隐藏；末次值只在详情中作为陈旧数据保留。',unbound:'缺关键点时不能显示正常或执行控制。'})[scenario];}
function renderStates(){
 const t=types.find(t=>t.id===state.matrix);
 $('#states-view').innerHTML=`<section class="paper matrix-toolbar"><div><h2>同一种设备，六种状态对照</h2><p>每个示例均使用同一个模板；无对应报警点或规则时明确标记，不用颜色伪造状态。</p></div><label>设备类型<select id="matrix-select">${types.map(t=>`<option value="${t.id}" ${t.id===state.matrix?'selected':''}>${esc(t.name)}</option>`).join('')}</select></label></section><div class="matrix-grid">${Object.keys(scenarioNames).map((s,i)=>`<section class="matrix-cell"><h3>${i+1}. ${scenarioNames[s]}</h3><div class="matrix-card compact">${renderCard(t,s,{interactive:false})}</div><p>${esc(matrixExplanation(t,s))}</p></section>`).join('')}</div><section class="paper" style="margin-top:18px"><h2>共同优先级</h2><p>当前数据未知／关键点缺失 → 灰色并停止断言当前工作状态；当前有效的故障／报警 → 红色；明确预警／越限 → 橙色；其余有效状态 → 浅绿。未恢复报警记录独立保留，离线不代表已消警。绿色不表示设备必须处于运行或开启。</p></section>`;
}
function renderReview(){
 $('#review-view').innerHTML=`<section class="paper"><h2>评审结论：按类型定义卡片，共用底层业务能力</h2><p>设备种类稳定，适合固化主值、辅助值、状态词典和能力边界。当前通用卡片依赖槽顺序和字段名称，容易让“运行、正常、在线”混用；专属卡片应通过明确角色绑定消除这些歧义。</p><ul class="scope-notes"><li>当前基础：33台设备、98点、6模块，实际盘点为15类；通用兜底单列。</li><li>页面样式：沿用现有浅色、蓝色导航和语义底色；72px总览保持小尺寸。</li><li>评审对象：类型是否覆盖、主次信息是否正确、状态文字是否明确、缺点时是否诚实。</li><li>本轮不改正式工程、发布版本、采集链路和控制授权；页面所有数值均为评审示例。</li></ul></section><div class="rules-grid">${reviewFindings.map((f,i)=>`<section class="finding"><span>${i+1}. ${esc(f.level)}</span><h3>${esc(f.title)}</h3><p>${esc(f.body)}</p></section>`).join('')}</div><section class="paper" style="margin-top:18px"><h2>评审与验证范围</h2><p>已核对当前工程目录和点位角色，并以实际运行总览作为视觉基准。该原型验证展示、筛选、状态切换、详情和评审意见，不代表正式类型持久化、真实控制能力或完整无障碍合规已实现。颜色始终配合状态文字与不同图标，依据 <a href="https://www.w3.org/WAI/WCAG22/Understanding/use-of-color.html" target="_blank" rel="noopener">W3C：不要只靠颜色传递信息</a>。</p></section>`;
}
function setView(view){
 if(!['gallery','inventory','states','review'].includes(view))view='gallery';state.view=view;
 for(const name of ['gallery','inventory','states','review'])$(`#${name}-view`).hidden=name!==view;
 document.querySelectorAll('[data-view]').forEach(b=>{b.classList.toggle('active',b.dataset.view===view);if(b.dataset.view===view)b.setAttribute('aria-current','page');else b.removeAttribute('aria-current');});
 if(view==='inventory')renderInventory();if(view==='states')renderStates();if(view==='review')renderReview();
 const titles={gallery:['辅控设备专属卡片','按设备组织读数与状态，保留紧凑总览，点击卡片查看点位定义和评审意见。'],inventory:['设备卡片清单','逐项核对主值、点位角色、控制边界和现有缺口，确认首期设备范围。'],states:['设备状态对照','同一设备的运行、停止、报警、故障、离线与未绑定并列查看。'],review:['设计评审与接入范围','明确本轮为什么拆类型、哪些点位还缺、正式接入还需要做什么。']};
 $('#page-title').textContent=titles[view][0];$('#page-description').textContent=titles[view][1];
 if(location.hash!==`#${view}`)history.replaceState(null,'',`#${view}`);
 window.scrollTo({top:0,behavior:'instant'});
}
function openDialog(id){
 const type=types.find(t=>t.id===id);if(!type)return;state.selected=id;const s=sample(type),r=state.reviews[id]||{status:'pending',note:''};
 const formatted=role=>{if(!role.bound)return '未绑定';const v=s.values[role.id];return role.type==='singlePoint'?`${v} · ${v?role.on:role.off}`:displayValue(v)+role.unit;};
 const canDemonstrate=['light','pump'].includes(id),blocked=s.unknown||s.tone==='danger';
 $('#dialog-content').innerHTML=`<header class="dialog-header">${icon(type.icon)}<div><h2 id="dialog-title">${esc(type.name)}卡片定义</h2><p>${esc(moduleName(type.module))} · ${type.count?type.count+'台现有设备':'兜底模板'} · 示例状态：${esc(scenarioNames[state.scenario])}</p></div><button class="dialog-close" aria-label="关闭卡片定义">${icon('close')}</button></header><div class="dialog-body"><div class="dialog-preview"><div>${renderCard(type,state.scenario,{interactive:false})}</div><div class="compact">${renderCard(type,state.scenario,{interactive:false})}</div></div><h3>展示规则</h3><p class="dialog-description">${esc(type.note)}</p><h3>图标动效</h3><p class="dialog-description">${esc(motionDescriptions[type.id])} 故障、离线或关键点未绑定时停用动效；动效为状态示意，不代表实际采样频率。顶栏可暂停，并跟随系统减少动态效果设置。</p><h3>点位角色与示例绑定</h3><div class="table-wrap"><table><thead><tr><th>角色 / 稳定键</th><th>类型</th><th>约束</th><th>${s.scenario==='offline'?'末次值（陈旧）':'示例值'}</th><th>绑定情况</th></tr></thead><tbody>${type.roles.map(role=>{const missing=!role.bound||s.scenario==='unbound'&&role.required;return `<tr><td class="point-role">${esc(role.name)}<br><code>${esc(role.id)}</code></td><td>${esc(({analog:'模拟量',singlePoint:'单点状态',enumeration:'枚举'})[role.type]||role.type)}</td><td>${role.required?'必选':'选配'}</td><td>${missing?'—':esc(formatted(role))}</td><td><span class="field-status ${missing?'missing':''}">${missing?'未绑定':'示例已绑定'}</span></td></tr>`;}).join('')}</tbody></table></div><div class="times"><span>示例源时间：${s.scenario==='offline'?'09:26:18.000':'09:42:18.000'}</span><span>示例接收时间：${s.scenario==='offline'?'09:26:18.120':'09:42:18.120'}</span><span>质量：${s.unknown?'陈旧／未知':'良好（示例）'}</span></div><h3>现有工程缺口</h3><p class="dialog-description">${esc(type.gap)}</p><h3>控制能力</h3><div class="control-demo"><p>${esc(type.controls)}</p>${canDemonstrate?`<button class="btn" data-demo="on" ${blocked?'disabled':''}>${id==='light'?'模拟开灯':'模拟启动'}</button><button class="btn" data-demo="off" ${blocked?'disabled':''}>${id==='light'?'模拟关灯':'模拟停止'}</button><p style="margin:9px 0 0">仅切换本页示例，不调用运行工程。离线、关键点未绑定或故障时禁用。</p>`:'<span class="unbound-text">无本页可执行操作；状态文字只读。</span>'}</div><h3>记录这类卡片的评审意见</h3><form class="review-form" id="review-form"><label>结论<select id="review-verdict"><option value="pending" ${r.status==='pending'?'selected':''}>待评审</option><option value="approved" ${r.status==='approved'?'selected':''}>认可</option><option value="adjust" ${r.status==='adjust'?'selected':''}>需调整</option></select></label><textarea id="review-note" maxlength="5000" aria-label="卡片评审意见" placeholder="例如：空调主值保留设定温度；风机需要就地/远方反馈…">${esc(r.note)}</textarea><div class="form-actions"><button class="btn primary" type="submit">保存评审意见</button><span>仅保存在当前浏览器，可从顶栏导出。</span></div></form></div>`;
 if(!$('#device-dialog').open)$('#device-dialog').showModal();
}
function closeDialog(){$('#device-dialog').close();state.selected=null;}
document.addEventListener('click',event=>{
 const button=event.target.closest('button');if(!button)return;
 if(button.dataset.view){setView(button.dataset.view);return;}
 if(button.dataset.module){state.module=button.dataset.module;renderGallery();return;}
 if(button.dataset.size){state.size=button.dataset.size;renderGallery();return;}
 if(button.classList.contains('dialog-close')){closeDialog();return;}
 if(button.dataset.open){openDialog(button.dataset.open);return;}
 if(button.classList.contains('device-card')){openDialog(button.dataset.type);return;}
 if(button.dataset.demo){const type=types.find(t=>t.id===state.selected),on=button.dataset.demo==='on';if(!type||sample(type).unknown||sample(type).tone==='danger')return;state.scenario='normal';$('#scenario-select').value='normal';state.overrides[type.id]={[type.id==='light'?'state':'running']:on,current:on?type.id==='light'?1.8:4.2:0};renderGallery();openDialog(type.id);notify('已切换本页示例，未发送设备命令。');return;}
});
$('#search-input').addEventListener('input',event=>{state.search=event.target.value;renderGallery();});
$('#scenario-select').addEventListener('change',event=>{state.scenario=event.target.value;state.overrides={};renderGallery();});
document.addEventListener('change',event=>{if(event.target.id==='matrix-select'){state.matrix=event.target.value;renderStates();}});
document.addEventListener('submit',event=>{
 if(event.target.id!=='review-form')return;event.preventDefault();
 state.reviews[state.selected]={status:$('#review-verdict').value,note:$('#review-note').value.trim()};
 try{localStorage.setItem(storageKey,JSON.stringify(state.reviews));notify('评审意见已保存在当前浏览器。');}catch{notify('当前浏览器无法持久保存，请使用顶栏导出。');}
 renderGallery();if(state.view==='inventory')renderInventory();
});
$('#device-dialog').addEventListener('click',event=>{if(event.target===$('#device-dialog')){const r=event.target.getBoundingClientRect();if(event.clientX<r.left||event.clientX>r.right||event.clientY<r.top||event.clientY>r.bottom)closeDialog();}});
$('#device-dialog').addEventListener('close',()=>{state.selected=null;});
$('#theme-button').addEventListener('click',()=>{const dark=document.documentElement.dataset.theme!=='dark';document.documentElement.dataset.theme=dark?'dark':'light';$('#theme-button').setAttribute('aria-label',dark?'切换浅色':'切换深色');});
$('#motion-button').addEventListener('click',()=>{
 const paused=document.documentElement.dataset.motion!=='paused';
 document.documentElement.dataset.motion=paused?'paused':'playing';
 $('#motion-button').textContent=paused?'恢复动效':'暂停动效';
 $('#motion-button').setAttribute('aria-pressed',String(paused));
});
$('#export-button').addEventListener('click',()=>{
 const report={schemaVersion:1,title:'辅控设备卡片设计评审',exportedAt:new Date().toISOString(),scope:{deviceTypes:15,equipment:33,points:98,fallbackTypes:1},types:types.map(t=>({typeId:t.id,name:t.name,module:moduleName(t.module),existingEquipment:t.count,main:t.main,required:t.required,optional:t.optional,gaps:t.gap,controlBoundary:t.controls,roles:t.roles.map(({value,...definition})=>definition),review:state.reviews[t.id]||{status:'pending',note:''}}))};
 const url=URL.createObjectURL(new Blob([JSON.stringify(report,null,2)],{type:'application/json'})),link=document.createElement('a');link.href=url;link.download='辅控设备卡片评审意见.json';link.click();setTimeout(()=>URL.revokeObjectURL(url),1000);notify('已导出16类卡片的定义与评审意见。');
});
window.addEventListener('hashchange',()=>setView(location.hash.slice(1)));
renderGallery();setView(location.hash.slice(1)||'gallery');
