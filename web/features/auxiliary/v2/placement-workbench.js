export function installPlacementWorkbench({root,state,MODULES,$,currentDevices,devicePointSlots,esc,icon,badge,site,statusBadge,openOverlay,closeOverlay,deviceCode,saveReview,render,notify,asset,listen}){
// Review-only spatial draft. Device identity, signals and point slots stay in app.js.
let placementEditor=null;
const PLACEMENT_ROOMS={
  1:[['控制室',70,64,330,250],['继保室',330,64,612,250],['通信室',612,64,890,250],['走廊',70,250,890,310],['蓄电池室',70,310,330,488],['消防泵房',330,310,612,488],['门厅',612,310,890,488]],
  2:[['值班室',70,64,330,250],['资料室',330,64,612,250],['会议室',612,64,890,250],['走廊',70,250,890,310],['设备间',70,310,480,488],['休息室',480,310,890,488]]
};
function placementRoom(floor,x,y){return PLACEMENT_ROOMS[floor]?.find(([,left,top,right,bottom])=>x*9.6>left&&x*9.6<right&&y*5.6>top&&y*5.6<bottom)?.[0]||null;}
function placementDraft(d){return placementEditor.draft[d.id]||{x:d.x,y:d.y,floor:d.floor,room:d.room,placed:d.placed!==false};}
function placementDevices(){return placementEditor.module==='overview'?currentDevices():currentDevices(placementEditor.module);}
function placementDirty(){return JSON.stringify(placementEditor.draft)!==JSON.stringify(placementEditor.baseline);}
function openPlacement(){
  const module=state.modules[state.site].includes(state.view)?state.view:'overview',ds=module==='overview'?currentDevices():currentDevices(module);
  placementEditor={site:state.site,module,floor:state.floor,selected:ds.find(d=>d.id===state.selected)?.id||ds[0]?.id||null,filter:'all',search:'',draft:{},baseline:{},pending:null,closing:false,error:'',message:'选择设备后点击底图放置，也可拖动设备或输入坐标。'};
  for(const d of ds)placementEditor.draft[d.id]={x:d.x,y:d.y,floor:d.floor,room:d.room,placed:d.placed!==false};
  placementEditor.baseline=JSON.parse(JSON.stringify(placementEditor.draft));
  openOverlay('<section class="placement-workbench" role="dialog" aria-modal="true" aria-labelledby="placement-title"></section>');
  // Background controls must not be reachable while an engineering draft is open.
  $('#app').inert=true;
  renderPlacement();
}
function placementBindingRows(d){
  return devicePointSlots(d).map(slot=>`<div><span>${slot.label}</span><code>${esc(slot.pointId)}</code></div>`).join('');
}
function renderPlacement(focusSelector){
  const e=placementEditor;if(!e)return;
  const ds=placementDevices(),d=ds.find(d=>d.id===e.selected),p=d?placementDraft(d):null,placed=ds.filter(d=>placementDraft(d).placed).length;
  const filtered=ds.filter(d=>{const p=placementDraft(d);return (e.filter==='all'||(e.filter==='unplaced'?!p.placed:p.placed&&p.floor===e.floor))&&(!e.search||`${d.name} ${d.id} ${p.room}`.toLowerCase().includes(e.search.toLowerCase()));});
  const locked=e.pending||e.closing,disabled=locked?'disabled':'';
  const root=$('.placement-workbench'),poolScroll=root.querySelector('.placement-device-list')?.scrollTop||0;
  root.innerHTML=`<header class="placement-header"><div><div class="placement-breadcrumb">工程配置 / ${MODULES[e.module].label}</div><h2 id="placement-title">设备空间配置</h2><p>${site().name} · 本浏览器评审副本</p></div><div class="placement-header-actions"><span class="badge ${placementDirty()?'warning':'neutral'}">${e.pending?'待确认移动':placementDirty()?'有未保存修改':'副本未修改'}</span><button class="close" data-placement="close" aria-label="关闭空间配置">${icon('close')}</button></div></header>
  <div class="placement-content"><aside class="placement-pool"><div class="placement-section-head"><h3>设备池</h3><span>${ds.length} 台</span></div><label class="placement-search">搜索设备<input type="search" id="placement-search" placeholder="名称、编号或房间" value="${esc(e.search)}" ${disabled}></label><div class="placement-pool-tabs" role="group" aria-label="设备池筛选">${[['all','全部'],['unplaced','待放置'],['floor','本层已放置']].map(([key,label])=>`<button data-placement-filter="${key}" aria-pressed="${e.filter===key}" ${disabled}>${label}${key==='unplaced'?` (${ds.length-placed})`:''}</button>`).join('')}</div><div class="placement-device-list">${filtered.map(device=>{const pos=placementDraft(device);return `<button class="placement-device ${e.selected===device.id?'selected':''}" data-placement-device="${device.id}" aria-pressed="${e.selected===device.id}" ${disabled}>${icon(device.icon)}<span><strong>${esc(device.name)}</strong><small>${pos.placed?`${pos.floor}F · ${esc(pos.room)}`:'待放置 · 保留设备与点位'}</small></span>${icon(pos.placed?'check':'pin')}</button>`;}).join('')||'<div class="empty">没有符合筛选的设备</div>'}</div><div class="placement-pool-note">放置的是设备，关联点位随设备展示。移除标记不会删除设备、读数或绑定。</div></aside>
  <section class="placement-canvas-panel"><div class="placement-canvas-toolbar"><div class="tabs" role="group" aria-label="编辑楼层">${[1,2].map(floor=>`<button data-placement-floor="${floor}" aria-pressed="${e.floor===floor}" class="${e.floor===floor?'active':''}" ${disabled}>控制楼 · ${floor===1?'一':'二'}层</button>`).join('')}</div><span class="small muted">${ds.filter(d=>{const p=placementDraft(d);return p.placed&&p.floor===e.floor;}).length} 台已放置 · 示意布局</span></div><div class="placement-canvas-area"><div class="site-plan placement-plan" data-placement-canvas="true" aria-label="控制楼${e.floor}层设备放置底图"><img src="${asset(`station-floor-${e.floor}.svg`)}" alt="控制楼${e.floor}层平面示意图" draggable="false">${ds.filter(d=>{const p=placementDraft(d);return p.placed&&p.floor===e.floor;}).map(device=>{const pos=placementDraft(device);return `<button class="plan-marker ${e.selected===device.id?'selected':''}" data-placement-marker="${device.id}" style="left:${pos.x}%;top:${pos.y}%" aria-label="${esc(device.name)}，${esc(pos.room)}，横向${pos.x}%，纵向${pos.y}%" aria-pressed="${e.selected===device.id}" ${disabled}>${icon(device.icon)}<span class="marker-code">${esc(deviceCode(device))}</span></button>`;}).join('')}</div></div><div class="placement-canvas-hint">${icon('info')}<span>${e.pending?'目标位置尚未应用，请先在右侧确认归属。':d?`当前选择：${esc(d.name)} · 点击底图或拖动调整，方向键可微调标记。`:'当前没有设备。'}</span></div></section>
  <aside class="placement-inspector"><div class="placement-section-head"><h3>所选设备</h3></div>${d?`<div class="placement-inspector-body">${e.pending&&!e.closing?`<div class="placement-confirm" role="alert"><strong>确认空间归属变更</strong><p>${p.floor}F / ${esc(p.room)} → ${e.pending.floor}F / ${esc(e.pending.room)}</p><p>设备名称与点位绑定保持原样。</p><button class="button primary" data-placement="confirm">确认归属并移动</button><button class="button" data-placement="reject">取消本次移动</button></div>`:''}<strong class="placement-device-name">${esc(d.name)}</strong><span class="badge neutral">${p.placed?'已放置':'待放置'}</span><dl class="placement-facts"><div><dt>设备编号</dt><dd>${esc(deviceCode(d))}</dd></div><div><dt>空间归属</dt><dd>${p.floor}F / ${esc(p.room)}</dd></div><div><dt>演示运行状态</dt><dd>${statusBadge(d)}</dd></div></dl><p class="small muted">位置配置与运行状态分别记录。</p><div class="placement-coordinates"><label>横向位置 %<input id="placement-x" type="number" min="5" max="95" step="0.1" value="${p.x}" ${disabled}></label><label>纵向位置 %<input id="placement-y" type="number" min="5" max="95" step="0.1" value="${p.y}" ${disabled}></label></div><button class="button" data-placement="coordinates" ${disabled}>${icon('pin')}按坐标${p.placed?'调整':'放置'}到 ${e.floor}F</button><button class="button placement-remove" data-placement="remove" ${disabled||!p.placed?'disabled':''}>${icon('minus')}移除图上标记</button><div class="placement-bindings"><h4>关联点位 · 演示</h4>${placementBindingRows(d)}<p>保持现有逻辑点引用，不在此编辑采集或控制。</p></div></div>`:'<div class="empty">当前模块没有设备</div>'}</aside></div>
  <footer class="placement-footer"><div><strong>已放置 ${placed} / ${ds.length} 台</strong><span id="placement-feedback" role="status" aria-live="polite" class="${e.error?'text-red':''}">${esc(e.error||e.message)}</span><small>仅保存浏览器副本 · 未接入正式工程草稿与发布</small></div><div class="placement-footer-actions">${e.closing?'<span>放弃未保存修改？</span><button class="button" data-placement="continue">继续编辑</button><button class="button" data-placement="discard">放弃并退出</button>':`<button class="button" data-placement="close">取消</button><button class="button primary" data-placement="save" ${locked?'disabled':''}>${icon('check')}保存位置副本</button>`}</div></footer>`;
  root.querySelector('.placement-device-list').scrollTop=poolScroll;
  if(focusSelector)root.querySelector(focusSelector)?.focus({preventScroll:true});
}
function placementFeedback(message,error=false){placementEditor.error=error?message:'';placementEditor.message=message;const el=$('#placement-feedback');if(el){el.textContent=message;el.classList.toggle('text-red',error);}}
function proposePlacement(x,y){
  const e=placementEditor;if(!e||e.pending||e.closing)return;
  if(!Number.isFinite(x)||!Number.isFinite(y)||x<5||x>95||y<5||y>95){placementFeedback('横向与纵向位置须为 5% 至 95% 的有效数值。',true);return;}
  x=Number(x.toFixed(1));y=Number(y.toFixed(1));const room=placementRoom(e.floor,x,y);if(!room){placementFeedback('请放在楼层房间或走廊内部，避免落在墙线或底图外。',true);return;}
  const d=placementDevices().find(d=>d.id===e.selected);if(!d)return;
  const old=placementDraft(d),next={x:Number(x.toFixed(1)),y:Number(y.toFixed(1)),floor:e.floor,room,placed:true};
  if(old.floor!==next.floor||old.room!==next.room){e.pending=next;e.error='';renderPlacement('[data-placement="confirm"]');return;}
  e.draft[d.id]=next;e.error='';e.message='位置已更新到编辑草稿，尚未保存浏览器副本。';renderPlacement(`[data-placement-marker="${d.id}"]`);
}
function finishPlacement(){placementEditor=null;$('#app').inert=false;closeOverlay(true);}
function placementCoordinatesChanged(){const e=placementEditor,p=e?.draft[e.selected],x=$('#placement-x'),y=$('#placement-y');return !!(p&&x&&y&&(x.value.trim()===''||y.value.trim()===''||Number(x.value)!==p.x||Number(y.value)!==p.y));}
function requestPlacementClose(){
  if(!placementEditor)return;
  if(placementDirty()||placementEditor.pending||placementCoordinatesChanged()){placementEditor.coordinateInput={x:$('#placement-x')?.value,y:$('#placement-y')?.value};placementEditor.closing=true;renderPlacement('[data-placement="continue"]');}
  else finishPlacement();
}
function savePlacement(){
  const e=placementEditor;if(!e||e.pending||e.closing)return;
  if(placementCoordinatesChanged()){const x=$('#placement-x'),y=$('#placement-y');if(!x.value.trim()||!y.value.trim()){placementFeedback('请填写横向与纵向位置。',true);return;}proposePlacement(Number(x.value),Number(y.value));if(e.pending||e.error)return;}
  const previous=state.placements,next={...previous};
  for(const d of placementDevices())next[e.site+':'+d.id]={...e.draft[d.id]};
  state.placements=next;
  if(!saveReview()){state.placements=previous;placementFeedback('浏览器存储不可用，位置未保存，请继续编辑或重试。',true);return;}
  const floor=e.floor;finishPlacement();state.floor=floor;render();root.querySelector('[data-action="placement"]')?.focus();notify('设备位置已保存为本浏览器副本，未执行工程发布。');
}
// Isolate draft events from the runtime page and retain a pointer-free placement path.
listen(root,'click',event=>{
  if(!placementEditor)return;
  const root=event.target.closest('.placement-workbench');if(!root)return;
  const e=placementEditor;
  if(Date.now()<placementSuppressClick&&(event.target===root||event.target.closest('[data-placement-marker],[data-placement-device],[data-placement-canvas]'))){event.preventDefault();return;}
  const control=event.target.closest('[data-placement],[data-placement-device],[data-placement-marker],[data-placement-filter],[data-placement-floor]');
  if(control){
    const a=control.dataset.placement;
    if(a==='close'){requestPlacementClose();return;}
    if(a==='continue'){e.closing=false;renderPlacement('[data-placement="close"]');if(e.coordinateInput){$('#placement-x').value=e.coordinateInput.x;$('#placement-y').value=e.coordinateInput.y;}return;}
    if(a==='discard'){finishPlacement();return;}
    if(e.closing)return;
    if(a==='confirm'){e.draft[e.selected]=e.pending;e.pending=null;e.message='空间归属及位置已更新到编辑草稿。';renderPlacement(`[data-placement-marker="${e.selected}"]`);return;}
    if(a==='reject'){e.pending=null;e.message='已取消本次移动。';renderPlacement('[data-placement="coordinates"]');return;}
    if(e.pending)return;
    if(a==='save'){savePlacement();return;}
    if(a==='remove'){e.draft[e.selected]={...e.draft[e.selected],placed:false};e.message='标记已移回待放置设备池，设备、读数与点位绑定保留。';renderPlacement('[data-placement="coordinates"]');return;}
    if(a==='coordinates'){const x=$('#placement-x'),y=$('#placement-y');if(!x.value.trim()||!y.value.trim()){placementFeedback('请填写横向与纵向位置。',true);return;}proposePlacement(Number(x.value),Number(y.value));return;}
    if(control.dataset.placementDevice||control.dataset.placementMarker){e.selected=control.dataset.placementDevice||control.dataset.placementMarker;const p=e.draft[e.selected];if(p.placed)e.floor=p.floor;e.message='已选择设备，点击底图可放置或移动。';e.error='';renderPlacement(control.dataset.placementMarker?`[data-placement-marker="${e.selected}"]`:`[data-placement-device="${e.selected}"]`);return;}
    if(control.dataset.placementFilter){e.filter=control.dataset.placementFilter;renderPlacement(`[data-placement-filter="${e.filter}"]`);return;}
    if(control.dataset.placementFloor){e.floor=Number(control.dataset.placementFloor);renderPlacement(`[data-placement-floor="${e.floor}"]`);return;}
  }
  const canvas=event.target.closest('[data-placement-canvas]');if(canvas&&!e.pending&&!e.closing){const rect=canvas.getBoundingClientRect();proposePlacement((event.clientX-rect.left)/rect.width*100,(event.clientY-rect.top)/rect.height*100);}
});
listen(root,'input',event=>{if(event.target.id!=='placement-search'||!placementEditor)return;const field=event.target,start=field.selectionStart,end=field.selectionEnd;placementEditor.search=field.value;renderPlacement('#placement-search');$('#placement-search').setSelectionRange(start,end);});
listen(root,'keydown',event=>{
  if(!placementEditor||!event.target.closest('.placement-workbench'))return;
  if(event.key==='Enter'&&['placement-x','placement-y'].includes(event.target.id)){event.preventDefault();$('[data-placement="coordinates"]')?.click();return;}
  const id=event.target.dataset.placementMarker;if(!id||!['ArrowLeft','ArrowRight','ArrowUp','ArrowDown'].includes(event.key)||placementEditor.pending||placementEditor.closing)return;
  event.preventDefault();const e=placementEditor;e.selected=id;const p=e.draft[id];proposePlacement(p.x+(event.key==='ArrowLeft'?-.5:event.key==='ArrowRight'?.5:0),p.y+(event.key==='ArrowUp'?-.5:event.key==='ArrowDown'?.5:0));
});
let placementDrag=null,placementSuppressClick=0;
listen(root,'pointerdown',event=>{
  const e=placementEditor,control=event.target.closest('[data-placement-marker],[data-placement-device]');
  if(!e||!control||e.pending||e.closing||event.button!==0)return;
  event.preventDefault();
  placementDrag={id:control.dataset.placementMarker||control.dataset.placementDevice,control,x:event.clientX,y:event.clientY,moved:false};
  control.setPointerCapture(event.pointerId);
});
listen(root,'pointermove',event=>{
  if(!placementDrag)return;const drag=placementDrag;
  if(Math.hypot(event.clientX-drag.x,event.clientY-drag.y)<5)return;
  drag.moved=true;drag.control.classList.add('placement-dragging');
  const canvas=$('[data-placement-canvas]'),rect=canvas.getBoundingClientRect(),marker=canvas.querySelector(`[data-placement-marker="${drag.id}"]`);
  if(marker&&placementEditor.draft[drag.id].floor===placementEditor.floor){marker.style.left=Math.max(5,Math.min(95,(event.clientX-rect.left)/rect.width*100))+'%';marker.style.top=Math.max(5,Math.min(95,(event.clientY-rect.top)/rect.height*100))+'%';}
});
listen(root,'pointerup',event=>{
  const drag=placementDrag;placementDrag=null;if(!drag||!placementEditor)return;
  drag.control.classList.remove('placement-dragging');if(!drag.moved)return;
  placementSuppressClick=Date.now()+250;const e=placementEditor;e.selected=drag.id;
  const rect=$('[data-placement-canvas]').getBoundingClientRect();
  // Restore the previous draft before applying or rejecting the proposed drop.
  renderPlacement();
  if(event.clientX<rect.left||event.clientX>rect.right||event.clientY<rect.top||event.clientY>rect.bottom){placementFeedback('未放到楼层底图内，已保留原位置。',true);return;}
  proposePlacement((event.clientX-rect.left)/rect.width*100,(event.clientY-rect.top)/rect.height*100);
});
listen(root,'pointercancel',()=>{if(placementDrag&&placementEditor){placementDrag=null;renderPlacement();}});

return {get isOpen(){return !!placementEditor;},open:openPlacement,close:requestPlacementClose,room:placementRoom};
}
