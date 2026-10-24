// Browser regression: serve web/ with Vite and open /tests/auxiliary-refresh.html.
// It uses an in-memory directory only; no login, API calls or device actions.
import {projectAuxiliarySnapshot} from '../features/auxiliary/projection.mjs';
import {cardDefinitions} from '../features/auxiliary/device-cards/definitions.mjs';
import {writeAuxiliaryHTML} from '../prototypes/aux-control-review/dom-update.mjs';
import {mountAuxiliaryPrototype} from '../prototypes/aux-control-review/runtime.mjs';
const host=document.querySelector('#surface'),result=document.querySelector('#result'),checks=[];
const check=(name,pass)=>checks.push({name,pass:!!pass});
try{
  const typeIds=['smoke','door','oil','sensor','light','pump'],counts=[8,6,4,9,3,3],points=[],readings={};
  const equipment=typeIds.flatMap((typeId,index)=>Array.from({length:counts[index]},(_,i)=>{
    const type=cardDefinitions.find(type=>type.id===typeId),equipmentId=typeId+i,roles=type.roles.filter(role=>role.required);
    const slots=roles.map(role=>({slotId:role.id,name:role.name,unit:role.unit,allowedPointTypes:[role.type==='analog'?'analog':'single_point']}));
    const pointBindings=roles.map(role=>{const pointId=equipmentId+'.'+role.id;points.push({pointId,metadataRevisionId:'r',sourceStatus:'active',canReadRealtime:true,sources:[{nodeId:'n',channelId:'c',bindingId:pointId,enabled:true}]});readings[JSON.stringify(['n',pointId])]={confirmed:true,state:{availability:'current',configRevision:'r',point:{value:role.type==='analog'?{kind:'float64',value:24.5}:{kind:'singlePoint',value:false},quality:{validity:'good',freshness:'fresh',test:false,substituted:false},sourceTime:{seconds:'1792100000',nanos:0},receivedTime:{seconds:'1792100000',nanos:0}}}};return {slotId:role.id,pointId};});
    return {equipmentId,stationId:'s',areaId:'',code:equipmentId,name:(typeId==='smoke'?'烟感':'设备')+i,category:type.category,configurationStatus:'ready',slots,pointBindings};
  }));
  const directory={projectId:'p',stations:[{stationId:'s',code:'S',name:'刷新回归站'}],areas:[],equipment};
  const snapshot=()=>projectAuxiliarySnapshot({directory,revisionId:'r',points,readings,alarms:[]});
  let rendered=0,visibleChanges=0;
  const page=mountAuxiliaryPrototype(host,{linkageRuntime:true,snapshot:snapshot(),asset:name=>'/prototypes/aux-control-review/assets/'+name,onRendered(){rendered++;},onVisiblePoints(){visibleChanges++;}});
  host.querySelector('[data-view="fire"]').click();host.querySelector('[data-mode="cards"]').click();
  const header=host.querySelector('.topbar'),nav=host.querySelector('.bottom-navigation'),input=host.querySelector('[data-input="device-search"]'),row=host.querySelector('tbody tr'),detail=row.querySelector('[data-device]');
  const observer=new MutationObserver(()=>{});observer.observe(host,{subtree:true,childList:true});
  const start=performance.now(),beforeRendered=rendered;
  for(let i=1;i<=100;i++){Object.values(readings)[0].state.point.sourceTime.nanos=i*1000000;page.update(snapshot());}
  const mutations=observer.takeRecords(),elapsed=performance.now()-start;observer.disconnect();
  check('100次点值更新保留顶栏、导航、搜索和设备行',header.isConnected&&nav.isConnected&&input.isConnected&&row.isConnected&&detail.isConnected);
  check('每次更新只通知一次渲染完成',rendered-beforeRendered===100);
  const matchingRow=host.querySelectorAll('tbody tr')[1];
  input.focus();input.value='烟感1';input.dispatchEvent(new CompositionEvent('compositionstart',{bubbles:true}));input.dispatchEvent(new InputEvent('input',{bubbles:true,isComposing:true,data:'烟感1'}));page.update(snapshot());
  check('中文组合输入不被点值更新替换或清空',input.isConnected&&host.querySelector('[data-input="device-search"]')===input&&input.value==='烟感1'&&host.querySelectorAll('tbody tr').length===8);
  input.dispatchEvent(new CompositionEvent('compositionend',{bubbles:true,data:'烟感1'}));
  check('组合输入结束后筛选并保留同设备行',host.querySelectorAll('tbody tr').length===1&&host.querySelector('tbody tr')===matchingRow);
  const search=host.querySelector('[data-input="device-search"]');search.value='';search.dispatchEvent(new InputEvent('input',{bubbles:true}));
  page.openDevice(equipment[0].equipmentId);const drawer=host.querySelector('.drawer'),pointAction=host.querySelector('[data-point-action]');page.update(snapshot());
  check('详情与点值操作节点保持连接',drawer?.isConnected&&pointAction?.isConnected);
  const drawerObserver=new MutationObserver(()=>{});drawerObserver.observe(host.querySelector('#overlay'),{childList:true});
  pointAction.focus();
  for(let i=101;i<=200;i++){Object.values(readings)[0].state.point.sourceTime.nanos=i*1000000;page.update(snapshot());}
  const drawerMutations=drawerObserver.takeRecords();drawerObserver.disconnect();
  check('详情在100次持续点值更新中不重建、不重播打开动画且保留焦点',drawer.isConnected&&host.querySelector('.drawer')===drawer&&pointAction===document.activeElement&&drawerMutations.every(record=>!record.removedNodes.length&&!record.addedNodes.length));
  host.querySelector('[data-action="close"]').click();
  for(let i=201;i<=210;i++){Object.values(readings)[0].state.point.sourceTime.nanos=i*1000000;page.update(snapshot());}
  check('手动关闭详情后持续点值更新不会重新打开',!host.querySelector('.drawer')&&!host.querySelector('#overlay').children.length);
  host.querySelector('[data-mode="map"]').click();
  let detached=0;customElements.define('aux-refresh-probe',class extends HTMLElement{disconnectedCallback(){detached++;}});
  const portal=host.querySelector('[data-aux-location-root]'),owned=document.createElement('aux-refresh-probe');owned.textContent='React-owned location';portal.append(owned);page.update(snapshot());
  check('位置图宿主与其独立渲染内容均不拆卸',portal.isConnected&&owned.isConnected&&portal.contains(owned)&&detached===0);
  host.querySelector('[data-mode="cards"]').click();host.querySelector('[data-action="appearance"]').click();page.update(snapshot());
  check('实时更新保留外观等非设备弹窗',!!host.querySelector('#appearance-body'));
  host.querySelector('[data-action="close"]').click();
  page.update(projectAuxiliarySnapshot({directory,revisionId:'r',points,readings:{},alarms:[]}));
  check('清除实时输入后立即显示未知',host.querySelector('tbody').textContent.includes('未知')&&!host.querySelector('tbody').textContent.includes('数据有效'));
  // A key change must replace an opaque portal; form properties and template
  // styles still update without replacing unrelated nodes.
  const scratch=document.createElement('div');host.append(scratch);
  writeAuxiliaryHTML(scratch,'<input type="checkbox" checked><div data-aux-location-root data-dom-key="a"><b>owned</b></div><span style="color:red">1</span>');
  const checkbox=scratch.querySelector('input'),oldPortal=scratch.querySelector('div');
  writeAuxiliaryHTML(scratch,'<input type="checkbox"><div data-aux-location-root data-dom-key="b"></div><span style="color:blue">2</span>',{patch:true});
  check('绑定切换、表单状态与CSSOM样式正确更新',!oldPortal.isConnected&&!checkbox.checked&&scratch.querySelector('span').style.color==='blue');scratch.remove();
  const eventHost=document.createElement('div');host.append(eventHost);
  writeAuxiliaryHTML(eventHost,'<div data-aux-events-root data-dom-key="device-a"></div>');
  const originalEvents=eventHost.firstChild,query=document.createElement('input');query.value='保持查询时间';originalEvents.append(query);
  writeAuxiliaryHTML(eventHost,'<div data-aux-events-root data-dom-key="device-a"></div>',{patch:true});
  check('设备事件插槽在实时刷新时保留React内容',originalEvents.isConnected&&originalEvents.contains(query)&&query.value==='保持查询时间');
  writeAuxiliaryHTML(eventHost,'<div data-aux-events-root data-dom-key="device-b"></div>',{patch:true});
  check('切换设备身份后替换事件插槽，不复用旧记录',!originalEvents.isConnected&&!eventHost.firstChild.children.length);eventHost.remove();
  host.querySelector('.bottom-navigation [data-view="linkage"]').click();
  const linkageHost=host.querySelector('[data-aux-linkage-root]'),linkageOwned=document.createElement('input');linkageOwned.value='原运行ID';linkageHost.append(linkageOwned);
  for(let i=0;i<5;i++)page.update(snapshot());
  check('已注入联动入口复用稳定插槽，实时刷新保留原运行和React内容',linkageHost===host.querySelector('[data-aux-linkage-root]')&&linkageOwned.isConnected&&linkageOwned.value==='原运行ID'&&!host.querySelector('[aria-label="联动接入状态"]'));
  host.querySelector('.bottom-navigation [data-view="overview"]').click();
  check('离开联动页拆卸动作宿主，不能在隐藏入口继续申请',!linkageHost.isConnected&&!linkageOwned.isConnected);
  const assets=document.createElement('div');host.append(assets);let resolved=0;
  const write=()=>writeAuxiliaryHTML(assets,'<img src="aux-asset:station.svg"><details><summary>身份</summary><p>设备</p></details>',{patch:true,resolveAsset(){resolved++;return 'data:image/svg+xml,%3Csvg xmlns="http://www.w3.org/2000/svg"/%3E';}});
  write();assets.querySelector('details').open=true;for(let i=0;i<10;i++)write();
  check('嵌入图片只解析一次且保留手动展开内容',resolved===1&&assets.querySelector('details').open);assets.remove();
  host.querySelector('[data-view="overview"]').click();
  page.setOverviewLocations([{id:'floor1',label:'控制楼 1F'},{id:'floor2',label:'控制楼 2F'}]);
  const beforeFloor=visibleChanges;
  page.setLocationPoints(points.map(point=>point.pointId).reverse());host.querySelector('[data-overview-scope="floor1"]').click();
  check('首页恢复三段切换且相同点集不因楼层顺序而重新订阅',host.querySelectorAll('[data-overview-scope]').length===3&&visibleChanges===beforeFloor);
  const drawingChoices=Array.from({length:6},(_,i)=>({id:'scene:pdf-'+i,label:'B3510S-D0208-0'+i+' 辅控设备布置参考图'}));
  page.setOverviewLocations(drawingChoices);
  const drawingPicker=host.querySelector('[data-change="overview-drawing"]');
  check('多张平面图用下拉选择，旧占位入口自动切换到有效图纸',drawingPicker?.options.length===6&&drawingPicker.value==='scene:pdf-0'&&host.querySelectorAll('[data-overview-scope]').length===2);
  drawingPicker.value='scene:pdf-4';drawingPicker.dispatchEvent(new Event('change',{bubbles:true}));page.update(snapshot());
  check('选择图纸后持续点值刷新保留选择器节点与当前图纸',drawingPicker.isConnected&&host.querySelector('[data-change="overview-drawing"]')===drawingPicker&&drawingPicker.value==='scene:pdf-4'&&host.querySelector('[data-overview-scope="scene:pdf-4"]')?.getAttribute('aria-pressed')==='true');
  page.setOverviewLocations(drawingChoices.slice(0,2));
  check('当前图纸移出目录后切换到有效图纸',host.querySelector('[data-overview-scope="scene:pdf-0"]')?.getAttribute('aria-pressed')==='true');
  page.setOverviewLocations([]);
  page.setOverviewLocations(drawingChoices);
  check('目录重新读取时保留平面视图与仍有效的图纸选择',host.querySelector('[data-change="overview-drawing"]')?.value==='scene:pdf-0');
  host.querySelector('[data-overview-scope="station"]').click();page.setOverviewLocations([]);
  const healthSnapshot=snapshot(),health=()=>host.querySelector('.station-health-panel');
  page.update(healthSnapshot);
  check('运行概况区分可用率、设备总数和启用模块',health().querySelector('.health-ring strong').textContent==='100%'&&health().querySelector('.health-inventory strong').textContent==='33'&&health().querySelector('.health-inventory').textContent.includes('6 个启用模块'));
  page.update({...healthSnapshot,devices:healthSnapshot.devices.map((d,i)=>i?d:{...d,status:'warning'})});
  check('有异常但有效的设备仍计入数据可用率',health().querySelector('.health-ring strong').textContent==='100%'&&health().querySelector('.health-indicator b').textContent==='1');
  page.update({...healthSnapshot,devices:healthSnapshot.devices.map((d,i)=>i?d:{...d,status:'offline'})});
  check('未知设备降低可用率且独立计数',health().querySelector('.health-ring strong').textContent==='96.9%'&&health().querySelectorAll('.health-indicator b')[2].textContent==='1');
  const healthAlarms=[{id:'recovered',device:equipment[0].equipmentId,title:'恢复未确认',severity:'warning',time:'记录',state:'recovered',ack:false},{id:'active',device:equipment[0].equipmentId,title:'活动已确认',severity:'warning',time:'记录',state:'active',ack:true}];
  page.update({...healthSnapshot,alarms:healthAlarms});
  check('待确认统计保留恢复未确认并排除已确认',health().querySelector('[data-health-pending] b').textContent==='1');
  health().querySelector('[data-health-pending]').click();
  const alarmStatus=host.querySelector('[data-change="alarm-status"]');alarmStatus.value='active';alarmStatus.dispatchEvent(new Event('change',{bubbles:true}));
  host.querySelector('.bottom-navigation [data-view="overview"]').click();health().querySelector('[data-health-pending]').click();
  check('运行概况入口重置旧筛选并进入待确认告警',host.querySelector('[data-change="alarm-status"]').value==='pending'&&host.querySelector('tbody').textContent.includes('恢复未确认')&&!host.querySelector('tbody').textContent.includes('活动已确认'));
  host.querySelector('.bottom-navigation [data-view="overview"]').click();
  for(const flags of [{alarmReady:false},{alarmUncertain:true},{preview:true}]){
    page.update({...healthSnapshot,...flags});
    check('告警未同步或预览不显示虚假零值 '+JSON.stringify(flags),health().querySelector('[data-health-pending]').disabled&&health().querySelector('[data-health-pending] b').textContent==='—'&&health().querySelector('.health-indicator b').textContent==='—');
  }
  page.update({...healthSnapshot,devices:[]});
  check('无设备时可用率显示缺省而非百分百',health().querySelector('.health-ring strong').textContent==='—'&&health().querySelector('.health-footer').textContent.includes('尚未配置设备'));
  page.destroy();
  const largePoints=[],largeReadings={},categories=[...Array(118).fill('fire'),...Array(18).fill('security'),...Array(94).fill('environment'),...Array(14).fill('lighting'),...Array(2).fill('water'),...Array(7).fill('general')];
  const largeEquipment=categories.map((category,i)=>{
    const id='device-'+i,name='设备'+i,slots=[],pointBindings=[];
    for(let j=0;j<(i<75?3:2);j++){
      const pointId='p-'+largePoints.length,label=j===0?'通信状态':j===1?'温度':'湿度',analog=j>0;
      slots.push({slotId:'slot-'+j,name:name+'#'+label,unit:'',allowedPointTypes:[analog?'analog':'single_point']});pointBindings.push({slotId:'slot-'+j,pointId});
      largePoints.push({pointId,metadataRevisionId:'large-r',sourceStatus:'active',canReadRealtime:true,sources:[{nodeId:'n',channelId:'c',bindingId:pointId,enabled:true}]});
      largeReadings[JSON.stringify(['n',pointId])]={confirmed:true,state:{availability:'current',configRevision:'large-r',point:{value:analog?{kind:'float64',value:25.123456789}:{kind:'singlePoint',value:false},quality:{validity:'good',freshness:'fresh',test:false,substituted:false},sourceTime:{seconds:'1792100000',nanos:0},receivedTime:{seconds:'1792100000',nanos:0}}}};
    }
    return {equipmentId:id,stationId:'s',areaId:'',code:id,name,category,configurationStatus:'ready',slots,pointBindings};
  });
  const largeDirectory={projectId:'p',stations:[{stationId:'s',code:'S',name:'大点表回归站'}],areas:[],equipment:largeEquipment};let visible=[];
  const largeSnapshot=()=>projectAuxiliarySnapshot({directory:largeDirectory,revisionId:'large-r',points:largePoints,readings:largeReadings,alarms:[]});
  const largePage=mountAuxiliaryPrototype(host,{snapshot:largeSnapshot(),asset:name=>'/prototypes/aux-control-review/assets/'+name,onVisiblePoints(ids){visible=ids;}});
  check('253台581点全部纳入总览订阅，不截取前128点',visible.length===581&&visible.includes('p-580'));
  check('581点当前有效时全站可用率为100且未知为0',host.querySelector('.health-ring strong').textContent==='100%'&&host.querySelectorAll('.health-indicator b')[2].textContent==='0');
  const largeHeader=host.querySelector('.topbar'),largeCard=host.querySelector('.environment-type-tile');
  check('环境分类汇总完整保留94台通用设备',largeCard.querySelector('.environment-type-total').textContent==='94台');
  for(let i=0;i<20;i++){largeReadings['["n","p-580"]'].state.point.sourceTime.nanos=i*1000000;largePage.update(largeSnapshot());}
  check('大点表持续刷新保留页面和摘要卡片节点',largeHeader.isConnected&&largeCard.isConnected);
  largeReadings['["n","p-580"]'].confirmed=false;largePage.update(largeSnapshot());
  check('末尾设备坏同步仍立即降低全站可用率',host.querySelector('.health-ring strong').textContent==='99.6%'&&host.querySelectorAll('.health-indicator b')[2].textContent==='1');
  largePage.destroy();
  const report={equipment:equipment.length,updates:100,detailUpdates:100,elapsedMs:Number(elapsed.toFixed(1)),removedNodes:mutations.reduce((n,m)=>n+m.removedNodes.length,0),addedNodes:mutations.reduce((n,m)=>n+m.addedNodes.length,0),drawerRemovedNodes:drawerMutations.reduce((n,m)=>n+m.removedNodes.length,0),checks};
  result.textContent=JSON.stringify(report,null,2);result.dataset.outcome=checks.every(check=>check.pass)?'passed':'failed';
}catch(error){result.textContent=error.stack;result.dataset.outcome='failed';}
