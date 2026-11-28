// Isolated fixture of the production v2 frame/runtime and typed projection.
// No backend session, publication or device command is created by this page.
import React,{useEffect,useRef,useState} from 'react';
import {createRoot} from 'react-dom/client';
import {AuxiliaryBusinessFrame} from '../features/auxiliary/v2/AuxiliaryBusinessFrame.jsx';
import {mountAuxiliarySurface} from '../features/auxiliary/v2/runtime.mjs';
import {projectAuxiliarySnapshot} from '../features/auxiliary/projection.mjs';
import {cardTemplateCatalog} from '../features/equipment/card-template-model.mjs';
import styles from '../features/auxiliary/v2/live-surface.css?url';
const points=[],readings={},equipment=[];
for(const [typeId,count] of [['sensor',12],['air',4],['water',3],['smoke',4],['door',4],['infrared',2],['light',6],['pump',2],['oil',2],['sf6',2],['pd',1]]){
 const type=cardTemplateCatalog.find(type=>type.id===typeId&&type.version===2);
 for(let i=0;i<count;i++){
  const id=`${typeId}-${i}`,roles=type.roles,slots=roles.map(role=>({slotId:role.id,name:role.name,unit:role.unit,allowedPointTypes:[role.type==='analog'?'analog':'single_point']}));
  const pointBindings=roles.map(role=>{const pointId=`${id}.${role.id}`;points.push({pointId,metadataRevisionId:'r',sourceStatus:'active',canReadRealtime:true,sources:[{nodeId:'n',channelId:'c',bindingId:pointId,enabled:true}]});
   const analog=role.id==='humidity'?62:role.id==='temperature'?26+i:role.id==='concentration'?.35:role.id==='discharge'?8:24;
   readings[JSON.stringify(['n',pointId])]={confirmed:true,state:{availability:'current',configRevision:'r',point:{value:role.type==='analog'?{kind:'float64',value:analog}:{kind:'singlePoint',value:['remote'].includes(role.id)},quality:{validity:'good',freshness:'fresh',test:false,substituted:false},sourceTime:{seconds:'1795586400',nanos:0},receivedTime:{seconds:'1795586400',nanos:0}}}};
   return {slotId:role.id,pointId};});
  equipment.push({equipmentId:id,stationId:'s',areaId:'area'+i%3,code:id,name:`${type.name} ${i+1}`,category:type.category,configurationStatus:'ready',cardTemplate:{schemaVersion:1,templateId:type.id,version:type.version,roles:roles.map(role=>({roleId:role.id,slotId:role.id,...(role.type==='singlePoint'?{activeValue:true}:{})}))},slots,pointBindings});
 }
}
const directory={projectId:'fixture',stations:[{stationId:'s',name:'隔离核对站',code:'S'}],areas:[0,1,2].map(i=>({areaId:'area'+i,stationId:'s',parentAreaId:'',name:['主控室','设备室','电缆层'][i],code:'A'+i})),equipment};
const stationName=new URLSearchParams(location.search).get('stationName')||'育仁变电站';
const snapshot=unknown=>projectAuxiliarySnapshot({directory,projectName:stationName,revisionId:'r',points,readings:unknown?{}:readings,alarms:unknown?null:[]});
const alarmSnapshot=()=>projectAuxiliarySnapshot({directory,revisionId:'r',points,readings,alarms:Array.from({length:8},(_,i)=>({rule:{ruleId:'layout-alarm-'+i,pointId:points[i].pointId,kind:'analogHigh',severity:i%2?'warning':'critical'},state:{active:true,synchronized:true,indeterminate:false,acknowledged:false,occurrenceId:'layout-occurrence-'+i}}))});
const context={business:'auxiliary',modules:['configuration','monitoring','screens','equipment','alarms','history','control'],workspaces:[{entryPath:'/ops'},{entryPath:'/engineering'},{entryPath:'/diagnostics'}]};
const readNavigationStyle=host=>JSON.stringify([...host.querySelectorAll('.bottom-navigation,.bottom-nav-shell,.bottom-module,.bottom-overview')].map(element=>{const css=getComputedStyle(element),rect=element.getBoundingClientRect();return [rect.width,rect.height,css.clipPath,css.borderRadius,css.fontSize,css.fontFamily,css.padding,css.display,css.gridTemplateColumns]}));
function App(){
 const [checks,setChecks]=useState(null);
 const [appearance,setAppearance]=useState(null);
 const [path,setPath]=useState('/ops'),[view,setView]=useState('setup'),[unknown,setUnknown]=useState(false),[pending,setPending]=useState(false);
 const root=useRef(),page=useRef(),locationContext=useRef();
 useEffect(()=>{
  if(path!=='/ops')return;const shadow=root.current.attachShadow({mode:'open'}),link=document.createElement('link'),host=document.createElement('section');link.rel='stylesheet';link.href=styles;host.className='aux-app aux-native';shadow.append(link,host);
  link.onload=()=>{page.current=mountAuxiliarySurface(host,{embeddedShell:true,onAppearance:value=>setAppearance(previous=>JSON.stringify(previous)===JSON.stringify(value)?previous:value),snapshot:snapshot(unknown),asset:name=>new URL('../features/auxiliary/assets/'+name,import.meta.url).href,linkageRuntime:true,onOpenEngineering:()=>setPath('/engineering'),onRendered(host,context){locationContext.current=context;const map=host.querySelector('[data-aux-overview-root]');if(map&&!map.childNodes.length){map.innerHTML='<p class="empty">隔离夹具 · 此处由正式工程位置组件装配底图</p>';}const control=host.querySelector('[data-aux-control-root]');if(control&&!control.childNodes.length)control.textContent='隔离夹具 · 正式 ControlRuntime 在这里核对已发布动作；不发送设备命令。';}});};
  return()=>{page.current?.destroy();page.current=null;};
 },[path]);
 useEffect(()=>{page.current?.update(snapshot(unknown));},[unknown]);
 function verify(){
  const host=root.current?.shadowRoot?.querySelector('.aux-app'),checks=[];if(!host||!page.current)return;
  const check=(label,pass)=>checks.push({label,pass:!!pass});
  page.current.update(snapshot(false));
  host.querySelector('[data-view="overview"]').click();
  const stationHeading=host.querySelector('.aux-home-masthead h1');
  check('首页使用已保存站名而非设备目录名称',stationHeading.textContent===stationName&&stationHeading.title===stationName);
  page.current.update({...snapshot(false),projectName:'育仁变电站（新站名）'});
  check('站名更新后同步标题并保留标题节点',host.querySelector('.aux-home-masthead h1')===stationHeading&&stationHeading.textContent==='育仁变电站（新站名）');
  page.current.update(snapshot(false));
  host.querySelector('[data-overview-layout="cards"]').click();
  host.querySelector('[data-home-expand="environment"]').click();
  check('子系统树展开参考图及位置视图且一次只展开一个分支',host.querySelectorAll('.aux-home-tree-children:not([hidden]) [data-home-diagram]').length===2&&!!host.querySelector('#aux-home-children-environment [data-home-location]')&&!host.querySelector('#aux-home-children-environment').hidden);
  host.querySelector('[data-home-diagram="architecture"][data-home-system="environment"]').click();
  check('架构图入口打开对应子系统图并保留固定设备面板',host.querySelector('.aux-home-diagram')?.dataset.homeDiagramSystem==='environment'&&!!host.querySelector('svg[aria-label="环境监控 · 架构图 · 参考示意"]')&&host.querySelectorAll('[data-station-control]').length===2);
  const diagram=host.querySelector('.aux-home-diagram');for(let i=0;i<100;i++)page.current.update(snapshot(false));
  check('实时更新保留当前图纸与节点',diagram.isConnected&&host.querySelector('.aux-home-diagram')===diagram);
  host.querySelector('[data-home-diagram="schematic"][data-home-system="environment"]').click();
  check('原理图入口显示供电及回路且无设备控制动作',host.querySelector('.aux-home-diagram')?.dataset.homeDiagramKind==='schematic'&&host.querySelector('.aux-home-diagram').textContent.includes('供电')&&!host.querySelector('.aux-home-diagram [data-device-control]'));
  host.querySelector('[data-home-expand="inspection"]').click();
  host.querySelector('[data-home-diagram="architecture"][data-home-system="inspection"]').click();
  check('未接入业务仅开放参考图且原业务入口仍禁用',host.querySelector('.aux-home-diagram')?.dataset.homeDiagramSystem==='inspection'&&host.querySelector('.aux-home-tree-group[aria-label="智能巡视图纸"] .aux-home-nav-item').disabled);
  host.querySelector('[data-overview-layout="cards"]').click();
  check('总览切换关闭图纸并保持原卡片入口',!host.querySelector('.aux-home-diagram')&&host.querySelectorAll('.aux-home-system-card').length===8);
  check('新主页含八个入口且待接入功能禁用',host.querySelectorAll('.aux-home-system-card').length===8&&host.querySelectorAll('.aux-home-system-card:disabled').length===2);
  check('首页复用业务导航且未装配模拟事件',!!host.querySelector('.aux-home-navigation [data-view="water"]')&&!host.textContent.includes('南河变电站')&&!host.textContent.includes('模拟记录'));
  const fixedLabels=['环境监控','在线监测','安全防卫','火灾消防','给排水监控','灯光控制','应急照明','智能巡视'];
  check('底栏和导航树固定为同序八个子模块',JSON.stringify([...host.querySelectorAll('.bottom-module')].map(el=>el.getAttribute('aria-label')))===JSON.stringify(fixedLabels)&&JSON.stringify([...host.querySelectorAll('.aux-home-nav-item span:not([class])')].map(el=>el.textContent))===JSON.stringify(fixedLabels));
  check('两项未接入模块在底栏和导航树均保持禁用且参考图可看',host.querySelectorAll('.bottom-module:disabled').length===2&&host.querySelectorAll('.aux-home-nav-item:disabled').length===2&&host.querySelector('.aux-home-navigation [data-home-expand="inspection"]'));
  host.querySelector('.aux-home-system-card[data-view="security"]').click();
  check('主页子系统入口到现有监控页',host.querySelector('h1').textContent==='安全防卫'&&!!host.querySelector('[data-mode="map"]'));
  const navigationStyle=()=>readNavigationStyle(host);
  const baselineNavigation=navigationStyle();
  const masthead=host.querySelector('.aux-home-masthead');
  for(const [id,label] of [['environment','环境监控'],['monitoring','在线监测'],['security','安全防卫'],['fire','火灾消防'],['water','给排水监控'],['lighting','灯光控制']]){
   host.querySelector(`[data-view="${id}"]`).click();
   const header=host.querySelector('.aux-home-masthead'),title=header?.querySelector('h1'),main=host.querySelector('main');
   check(label+'共用首页标题栏且只有一个页面标题',header===masthead&&title?.textContent===label&&host.querySelectorAll('h1').length===1&&host.dataset.monitorMasthead==='true');
   const settings=header.querySelector('[data-action="home-menu"]');
   check(label+'去除工程名并将设置放在刷新左侧',!header.querySelector('[data-action="project-picker"]')&&settings.closest('.aux-home-header-end')&&settings.nextElementSibling?.dataset.action==='refresh'&&settings.getBoundingClientRect().left>host.getBoundingClientRect().width/2);
   check(label+'菜单刷新全屏入口保持且正文位于标题下方',!!header?.querySelector('[data-action="home-menu"]')&&!!header?.querySelector('[data-action="refresh"]')&&!!header?.querySelector('.presentation-trigger')&&main.getBoundingClientRect().top>=header.getBoundingClientRect().bottom-1);
   const activeButtons=host.querySelectorAll('.bottom-navigation [aria-current="page"]');
   const underline=activeButtons.length===1?getComputedStyle(activeButtons[0],'::after'):null;
   check(label+'底部按钮组与首页布局一致且只选中当前页',navigationStyle()===baselineNavigation&&activeButtons[0]?.dataset.view===id&&underline?.display==='block'&&underline.backgroundColor==='rgb(54, 220, 255)'&&underline.left==='8px'&&underline.right==='8px');
   page.current.update(snapshot(false));
   check(label+'量测更新不重建标题栏',header.isConnected&&host.querySelector('.aux-home-masthead')===header&&title.textContent===label);
  }
  host.querySelector('[data-view="overview"]').click();
  host.querySelector('[data-overview-layout="station"]').click();
  check('返回首页底栏形状尺寸保持且只选中总览',navigationStyle()===baselineNavigation&&host.querySelectorAll('.bottom-navigation [aria-current="page"]').length===1&&host.querySelector('.bottom-navigation [aria-current="page"]').dataset.view==='overview');
  const nav=host.querySelector('.bottom-navigation'),heading=host.querySelector('#v2-overview-title');
  check('站区保留中央大图与两控制面板并移除室外分区入口',!!host.querySelector('.station-central .station-scene-bg')&&host.querySelectorAll('[data-station-control]').length===2&&!host.querySelector('.scene-zone-button'));
  for(let i=0;i<100;i++)page.current.update(snapshot(false));
  check('100次更新保留底栏和概况节点',nav.isConnected&&heading.isConnected);
  page.current.openDevice('light-0');const control=host.querySelector('[data-aux-control-root]'),content=control?.firstChild;
  for(let i=0;i<20;i++)page.current.update(snapshot(false));
  check('设备控制宿主跨刷新保留',control?.isConnected&&control.firstChild===content);
  host.querySelector('[data-action="close"]').click();
  check('关闭设备清理控制宿主',!host.querySelector('[data-aux-control-root]'));
  page.current.update(snapshot(true));
  check('未知告警不显示零条成功',host.querySelector('[data-health-pending]').disabled&&host.querySelector('.station-alarm-panel').textContent.includes('待同步'));
  check('未知设备动作禁用',Array.from(host.querySelectorAll('[data-device-control]')).every(button=>button.disabled));
  page.current.update(snapshot(false));
  host.querySelector('[data-view="monitoring"]').click();
  check('在线监测保持独立导航',host.querySelector('h1').textContent==='在线监测');
  const reference={...locationContext.current,projectId:'fixture',revisionId:'r',empty:true};
  page.current.setLocationAvailability({...reference,revisionId:'old'});
  check('过期位置图回执不切换设备列表',!!host.querySelector('.map-layout'));
  page.current.setLocationAvailability(reference);
  check('成功读取空位置图目录后显示设备列表',!!host.querySelector('table'));
  host.querySelector('[data-mode="map"]').click();
  page.current.setLocationAvailability(reference);
  check('明确选择位置视图后保留空图提示',!!host.querySelector('.map-layout'));
  page.current.openDevice('air-0');
  check('所有测点保留可展开的采集来源',host.querySelectorAll('.drawer-point').length===host.querySelectorAll('.drawer-point-source').length);
  const point=host.querySelector('.drawer-point-source');point.open=true;
  page.current.update(snapshot(false));
  check('点值更新保持已展开来源和历史入口',point.isConnected&&point.open&&!!point.querySelector('[data-point-action="history"]'));
  host.querySelector('[data-action="close"]').click();
  host.querySelector('[data-view="overview"]').click();
  host.querySelector('[data-overview-layout="cards"]').click();
  check('卡片总览不再重复显示独立安防面板',!!host.querySelector('.v2-card-controls')&&!host.querySelector('.v2-access-panel'));
  page.current.update(snapshot(true));
  check('缺失温度不显示null或NaN',!/(?:null|NaN)\s*℃/.test(host.textContent));
  page.current.update(snapshot(false));
  host.querySelector('[data-overview-layout="station"]').click();
  check('站区总览固定灯光空调',host.querySelectorAll('[data-station-control]').length===2&&!!host.querySelector('[data-equipment-tab="air"]'));
  const generic={...directory,equipment:equipment.map(item=>({...item,category:snapshot(false).devices.find(device=>device.id===item.equipmentId).module,cardTemplate:undefined}))};
  page.current.update(projectAuxiliarySnapshot({directory:generic,revisionId:'r',points,readings,alarms:[]}));
  check('未绑定照明显示真实设备并仅提供配置',host.querySelectorAll('[data-unconfigured-light]').length===6&&!host.querySelector('[data-unconfigured-light] [data-device-control]'));
  check('未绑定空调保留配置入口且不提供设备动作',!!host.querySelector('[data-configure-control="air"]')&&!host.querySelector('.v2-equipment-panel [data-device-control]')&&!host.querySelector('.v2-equipment-panel [role="tab"]'));
  const empty={projectId:'fixture',stations:[{stationId:'empty',name:'空白站',code:'E'}],areas:[],equipment:[]};
  page.current.update(projectAuxiliarySnapshot({directory:empty,revisionId:'r',points:[],readings:{},alarms:[]}));
  check('切换空站仍保留灯光空调',host.querySelectorAll('[data-station-control]').length===2&&!!host.querySelector('[data-configure-control="light"]')&&!!host.querySelector('[data-configure-control="air"]'));
  host.querySelector('[data-overview-layout="cards"]').click();
  check('空站卡片总览也保留两种面板',host.querySelectorAll('.v2-card-controls [data-station-control]').length===2);
  page.current.update(snapshot(false));
  host.querySelector('[data-overview-layout="station"]').click();
  check('科技蓝标题与底部指标保留',!!host.querySelector('.aux-home-masthead h1')&&host.dataset.homeOverview==='true'&&getComputedStyle(host.querySelector('#app')).display==='grid');
  check('主页不再显示PowerComm品牌文字',!host.textContent.includes('PowerComm'));
  check('首页告警位于固定控制面板之后',host.querySelector('.aux-home-right').firstElementChild.classList.contains('aux-home-controls'));
  check('目录和设备数保持',host.querySelector('.v2-overview-metrics').textContent.includes('42'));
  page.current.update(alarmSnapshot());
  check('告警摘要保留超过两条记录并可滚动核查',host.querySelectorAll('.aux-home-alarms .alarm-item').length===8);
  page.current.update(snapshot(false));
  setChecks(checks);
 }
 async function verifyPresentation(){
  const host=root.current?.shadowRoot?.querySelector('.aux-app'),results=[];if(!host||!page.current)return;
  const check=(label,pass)=>results.push({label,pass:!!pass});
  const settle=async condition=>{const limit=performance.now()+4000;while(!condition()&&performance.now()<limit)await new Promise(requestAnimationFrame);await new Promise(requestAnimationFrame);return condition();};
  const descriptor=Object.getOwnPropertyDescriptor(host,'requestFullscreen');
  try{
   for(const fallback of [false,true]){
    if(fallback)Object.defineProperty(host,'requestFullscreen',{configurable:true,value:()=>Promise.reject(new Error('fixture fullscreen denied'))});
    page.current.update(snapshot(false));host.querySelector('[data-view="overview"]').click();
    host.querySelector('[data-action="enter-presentation"]').click();
    await settle(()=>host.dataset.presentation==='true'&&!host.querySelector('.aux-home-masthead .presentation-trigger').disabled);
    const prefix=fallback?'窗口内全屏回退':'全屏展示',baselineNavigation=readNavigationStyle(host);
    check(prefix+'确实进入展示状态',host.dataset.presentation==='true'&&(!fallback||host.dataset.nativeFullscreen==='false'));
    check(prefix+'进入后保留主页网格',getComputedStyle(host.querySelector('.aux-home-overview')).display==='grid');
    check(prefix+'导航图标维持24px',host.querySelector('.aux-home-system-icon').getBoundingClientRect().width===24);
    host.querySelector('[data-overview-layout="cards"]').click();
    check(prefix+'八子系统和固定控制面板保持',host.querySelectorAll('.aux-home-system-card').length===8&&host.querySelector('.v2-control-panel').getBoundingClientRect().height===280&&host.querySelector('.v2-equipment-panel').getBoundingClientRect().height===220);
    host.querySelector('[data-overview-layout="station"]').click();
    for(let i=0;i<100;i++)page.current.update(snapshot(false));
    const center=host.querySelector('.aux-home-center').getBoundingClientRect(),summary=host.querySelector('.v2-runtime-overview').getBoundingClientRect(),right=host.querySelector('.aux-home-right').getBoundingClientRect();
    check(prefix+'实时更新后鸟瞰与右列保持对齐',!!host.querySelector('.station-scene-bg')&&Math.abs(center.top-right.top)<1&&Math.abs(summary.bottom-right.bottom)<1);
    if(innerWidth>=1200&&innerHeight>=900){const main=host.querySelector('.main');check(prefix+'大屏完整显示且无整页滚动',main.scrollHeight===main.clientHeight&&main.scrollWidth===main.clientWidth);}
    for(const [id,label] of [['environment','环境监控'],['monitoring','在线监测'],['security','安全防卫'],['fire','火灾消防'],['water','给排水监控'],['lighting','灯光控制']]){
     host.querySelector(`[data-view="${id}"]`).click();
     const header=host.querySelector('.aux-home-masthead'),main=host.querySelector('main');
     check(prefix+label+'标题底栏与退出按钮保持且不遮挡正文',readNavigationStyle(host)===baselineNavigation&&header?.querySelector('h1')?.textContent===label&&header.querySelector('.presentation-trigger').getAttribute('aria-label')==='退出全屏'&&main.getBoundingClientRect().top>=header.getBoundingClientRect().bottom-1);
    }
    host.querySelector('[data-view="overview"]').click();
    host.querySelector('.aux-home-masthead .presentation-trigger').click();
    await settle(()=>host.dataset.presentation==='false'&&!host.querySelector('.aux-home-masthead .presentation-trigger').disabled);
    check(prefix+'退出后网格和卡片尺寸恢复',getComputedStyle(host.querySelector('.aux-home-overview')).display==='grid'&&host.querySelector('.v2-control-panel').getBoundingClientRect().height===280&&host.querySelector('.v2-equipment-panel').getBoundingClientRect().height===220);
   }
  }catch(error){results.push({label:'全屏回归异常：'+error.message,pass:false});}
  finally{if(descriptor)Object.defineProperty(host,'requestFullscreen',descriptor);else delete host.requestFullscreen;}
  setChecks(results);
 }
 const navigation=Object.fromEntries(['setup','overview','equipment','placement','screens','alarms','control','forwarding','publication','users'].map(id=>[id,{disabled:pending&&id!==view,hidden:false}]));
 return <div className="pc-app-shell" data-auxiliary-v2="true"><AuxiliaryBusinessFrame context={context} path={path} session={{user:{username:'隔离核对员'}}} appearance={appearance} onRuntimeAction={action=>root.current?.shadowRoot?.querySelector(`[data-action="${action}"]`)?.click()} state={{engineeringView:view,pending,navigation}} onAction={action=>{if(pending&&action.view!==view)return;setPath('/'+action.workspace);if(action.view)setView(action.view);}}>
  {path==='/ops'?<div ref={root} className="aux-prototype-host"/>:<section className="scada-workspace"><div className="cfg-heading"><div className="cfg-breadcrumb">工程配置 / 隔离核对</div><h1>{view}</h1></div><div className="cfg-versionbar"><div><span>工程草稿</span><strong>隔离夹具</strong></div><div><span>已发布</span><strong>未连接服务</strong></div><div><span>实际生效</span><strong>待核验</strong></div></div><p>此页核对复制的 v2 配置布局；实际工程由同位置的正式控制器装配。</p><button className="button" onClick={()=>setPending(value=>!value)}>切换未保存编辑</button></section>}
 </AuxiliaryBusinessFrame><button id="fixture-fullscreen-checks" onClick={verifyPresentation} style={{position:'fixed',bottom:0,left:560,zIndex:1000}}>运行全屏布局回归</button><button id="fixture-checks" onClick={verify} style={{position:'fixed',bottom:0,left:220,zIndex:1000}}>运行界面回归</button>{checks&&<output id="fixture-result" data-passed={String(checks.every(item=>item.pass))} style={{position:'fixed',top:72,left:12,zIndex:1000,background:'white'}}>{checks.map(item=>(item.pass?'通过：':'失败：')+item.label).join(' · ')}</output>}<button id="fixture-alarm-layout" onClick={()=>page.current?.update(alarmSnapshot())} style={{position:'fixed',bottom:0,left:350,zIndex:1000}}>隔离夹具：加载8条告警</button><button id="fixture-unknown" onClick={()=>setUnknown(value=>!value)} style={{position:'fixed',bottom:0,left:0,zIndex:1000}}>隔离夹具：切换未知数据</button></div>;
}
createRoot(document.getElementById('root')).render(<App/>);
