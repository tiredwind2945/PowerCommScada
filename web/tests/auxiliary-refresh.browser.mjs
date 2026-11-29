import {auxiliaryAsset} from '../features/auxiliary/native-assets.mjs';
// Browser regression: serve web/ with Vite and open /tests/auxiliary-refresh.html.
// It uses an in-memory directory only; no login, API calls or device actions.
import {projectAuxiliarySnapshot} from '../features/auxiliary/projection.mjs';
import {cardDefinitions} from '../features/auxiliary/device-cards/definitions.mjs';
import {writeAuxiliaryHTML} from '../features/auxiliary/v2/dom-update.mjs';
import {mountAuxiliarySurface} from '../features/auxiliary/v2/runtime.mjs';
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
  let rendered=0,openedAlarms=0;
  const page=mountAuxiliarySurface(host,{linkageRuntime:true,snapshot:snapshot(),asset:auxiliaryAsset,onRendered(){rendered++;},onOpenAlarms(){openedAlarms++;},onOpenEngineering(){}});
  host.querySelector('[data-view="fire"]').click();host.querySelector('[data-mode="cards"]').click();
  const header=host.querySelector('.aux-home-masthead'),nav=host.querySelector('.bottom-navigation'),input=host.querySelector('[data-input="device-search"]'),row=host.querySelector('tbody tr'),detail=row.querySelector('[data-device]');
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
  pointAction.closest('details').open=true;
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
  host.querySelector('[data-mode="cards"]').click();
  host.querySelector('[data-action="home-menu"]').click();
  const menu=host.querySelector('.aux-monitor-menu');page.update(snapshot());
  check('实时更新保留监控菜单',menu.isConnected&&host.querySelector('.aux-monitor-menu')===menu);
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
  const assets=document.createElement('div');host.append(assets);let resolved=0;
  const write=()=>writeAuxiliaryHTML(assets,'<img src="aux-asset:station.svg"><details><summary>身份</summary><p>设备</p></details>',{patch:true,resolveAsset(){resolved++;return 'data:image/svg+xml,%3Csvg xmlns="http://www.w3.org/2000/svg"/%3E';}});
  write();assets.querySelector('details').open=true;for(let i=0;i<10;i++)write();
  check('嵌入图片只解析一次且保留手动展开内容',resolved===1&&assets.querySelector('details').open);assets.remove();
  host.querySelector('.bottom-navigation [data-view="overview"]').click();
  const healthSnapshot=snapshot();
  const metric=label=>[...host.querySelectorAll('.v2-overview-metrics > *')].find(item=>item.firstElementChild.textContent.trim()===label)?.querySelector('b')?.firstChild.textContent;
  const pending=()=>host.querySelector('[data-health-pending]');
  page.update(healthSnapshot);
  check('运行概况区分可用率和设备总数',metric('采集数据可用率')==='100%'&&metric('设备总数')==='33');
  page.update({...healthSnapshot,devices:healthSnapshot.devices.map((d,i)=>i?d:{...d,status:'warning'})});
  check('异常但有效的设备仍计入采集数据可用率',metric('采集数据可用率')==='100%'&&metric('异常设备')==='1');
  page.update({...healthSnapshot,devices:healthSnapshot.devices.map((d,i)=>i?d:{...d,status:'offline'})});
  check('未知设备降低采集数据可用率且独立计数',metric('采集数据可用率')==='96.9%'&&metric('数据未知')==='1');
  const healthAlarms=[{id:'recovered',device:equipment[0].equipmentId,title:'恢复未确认',severity:'warning',time:'记录',state:'recovered',ack:false},{id:'active',device:equipment[0].equipmentId,title:'活动已确认',severity:'warning',time:'记录',state:'active',ack:true}];
  page.update({...healthSnapshot,alarms:healthAlarms});
  check('待确认统计计入恢复未确认并排除已确认',pending().querySelector('b').firstChild.textContent==='1');
  pending().click();
  check('运行概况沿正式工作区回调打开告警中心',openedAlarms===1);
  for(const [state,flags] of [
    ['未同步',{alarmReady:false}],
    ['设备告警不确定',{alarmUncertain:true,uncertainAlarmDeviceIds:new Set([equipment[0].equipmentId])}],
    ['草稿预览',{preview:true}],
  ]){
    page.update({...healthSnapshot,...flags});
    check(state+'时告警统计显示未知',pending().disabled&&pending().querySelector('b').firstChild.textContent==='—'&&metric('异常设备')==='—');
  }
  page.update({...healthSnapshot,devices:[]});
  check('无设备时可用率显示缺省',metric('采集数据可用率')==='—');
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
  const largePage=mountAuxiliarySurface(host,{snapshot:largeSnapshot(),asset:auxiliaryAsset,onVisiblePoints(ids){visible=ids;}});
  check('253台581点全部纳入总览订阅，不截取前128点',visible.length===581&&visible.includes('p-580'));
  check('581点当前有效时全站可用率为100且未知为0',metric('采集数据可用率')==='100%'&&metric('数据未知')==='0');
  host.querySelector('[data-overview-layout="cards"]').click();
  const largeHeader=host.querySelector('.aux-home-masthead'),largeCard=host.querySelector('.aux-home-system-card[data-view="environment"]');
  check('分系统总览完整保留94台通用环境设备',largeCard.textContent.includes('94'));
  for(let i=0;i<20;i++){largeReadings['["n","p-580"]'].state.point.sourceTime.nanos=i*1000000;largePage.update(largeSnapshot());}
  check('大点表持续刷新保留页面和摘要卡片节点',largeHeader.isConnected&&largeCard.isConnected);
  largeReadings['["n","p-580"]'].confirmed=false;largePage.update(largeSnapshot());
  check('末尾设备坏同步仍立即降低全站可用率',metric('采集数据可用率')==='99.6%'&&metric('数据未知')==='1');
  largePage.destroy();
  const report={equipment:equipment.length,updates:100,detailUpdates:100,elapsedMs:Number(elapsed.toFixed(1)),removedNodes:mutations.reduce((n,m)=>n+m.removedNodes.length,0),addedNodes:mutations.reduce((n,m)=>n+m.addedNodes.length,0),drawerRemovedNodes:drawerMutations.reduce((n,m)=>n+m.removedNodes.length,0),checks};
  result.textContent=JSON.stringify(report,null,2);result.dataset.outcome=checks.every(check=>check.pass)?'passed':'failed';
}catch(error){result.textContent=error.stack;result.dataset.outcome='failed';}
