import {sceneModel} from '../spatial/scene-placements.mjs';
import {deviceDrawing,selectedPage} from '../spatial/device-models.mjs';
import {spatialEnabled,spatialTabLabel} from '../spatial/sections.mjs';
import {homeLocationChoices} from './home-locations.mjs';
import {homeSystems,renderHomeOverview,homeSystemDefinitions} from './home-overview.mjs';
import {renderHomeDiagram,validHomeDiagram} from './home-diagrams.mjs';
import {v2Snapshot} from './project-snapshot.mjs';
import {auxiliaryControlAction} from '../../control/intent.mjs';
import {overviewAbnormalCount,overviewAlarmsKnown,overviewInventory,overviewPriority} from '../overview-v2.mjs';
import {auxiliaryTopology,emptyTopologyFilters,topologyPointIds,topologyEnabled} from '../topology.mjs';
import {renderAuxiliaryTopology} from '../topology-render.mjs';
import {professionalOverview,professionalPointIds,emptyProfessionalFilters} from '../professional-overview.mjs';
import {renderProfessionalOverview} from '../professional-overview-render.mjs';
import {createMonitoringLinkIndex,monitoringLinkContext,monitoringLinkPointIds,monitoringLinkPage} from '../monitoring-links.mjs';
import {monitoringContextHTML,monitoringDetailHTML} from '../monitoring-render.mjs';
import {summarizeEnvironment,renderEnvironmentSummary} from './environment-summary.mjs';
import {dataQuality,measurementInsight,sourceTimeText,latestSourceTimeText,DEVICE_TYPE_LABELS} from './measurement-presentation.mjs';
import {QUICK_CONTROL_GROUPS,controlState,summarizeQuickControl} from './quick-control-summary.mjs';
import {deviceControlGroups,renderDeviceControlPanel} from './device-control-panel.mjs';
import {createLightingScenes,lightingSceneSummary,planLightingScene} from './lighting-scenes.mjs';
import {rankIncidentAlarms,incidentForDevice,relatedIncidentDevices,incidentDuration,densePlanGroups,incidentVerification} from './incident-workflow.mjs';
import {renderIncidentDrawer} from './incident-workflow-view.mjs';
import {renderTemperatureHistory} from './trend-evidence.mjs';
import {stationSceneMeasurements} from './station-workspace.mjs';
import {monitoringOverview,monitoringItem} from './monitoring-presentation.mjs';
import {renderMonitoringItems,renderMonitoringDetail} from './monitoring-view.mjs';
import {buildStationRegions} from './station-regions.mjs';
import {stationBirdseyeModel,stationBirdseyeRealtimePoints,renderBirdseyeTools,renderStationBirdseye,renderBirdseyeArea} from './station-birdseye.mjs';
import {renderRegionStatus,renderStationRoomMarker,renderStationRegionWorkspace} from './station-regions-view.mjs';
import {controlShortlist,unresolvedOperations,expandControlDemoDevices} from './control-usability.mjs';
import {renderControlPicker,renderControlMode,renderPendingOperations} from './control-usability-view.mjs';
import {renderControlMenu,createLocalOperationJournal} from './control-context.mjs';
import {controlPlanFingerprint,renderControlConfirmation} from './control-confirmation.mjs';
import {renderPolicyStatus,renderOperationHistory} from './control-context-view.mjs';
import {createConfigurationWorkbench} from './configuration-workbench.mjs';
import {moduleAlarms,moduleAlarmState,isPendingAlarm,summarizeAuxiliaryAlarms} from '../alarm-summary.mjs';
import {installPlacementWorkbench} from './placement-workbench.js';
import {compactSignalLabel,binarySignalPresentation,compactPointTime} from '../summary-presentation.mjs';
import {renderDeviceCard} from '../device-cards/card-renderer.mjs';
import {locationDevicePresentation} from '../location-presentation.mjs';
import {writeAuxiliaryHTML} from './dom-update.mjs';
import {auxiliaryHomeRealtimeBudget,auxiliaryPointBudget,auxiliaryPointIds} from '../point-budget.mjs';
import {environmentOverview,environmentTypeId,groupDevicesByLocation} from '../environment-overview.mjs';
import {renderEnvironmentOverview,environmentGroupOptions} from '../environment-overview-render.mjs';
import {auxiliarySections,equipmentCategories,sectionForModule,sectionForDevice,sectionDevices} from './navigation.mjs';
import {renderDeviceStatistics} from './device-statistics.mjs';
const HOME_PANELS=[
 {type:'light',label:'灯光',icon:'lighting'},
 {type:'air',label:'空调',icon:'air-conditioner'},
 {type:'fan',label:'风机',icon:'fan'},
];

export function mountAuxiliarySurface(root,options={}){
const production=true,ownerDocument=root.ownerDocument||root;
root.dataset.shellEmbedded=String(options.embeddedShell===true);
const appearanceRoot=production?root:ownerDocument.documentElement;
let snapshot=v2Snapshot(options.snapshot),disposed=false,placement=null,lastPointIds='',lastDrawerPointIds='',linkedPoints=null,linkedRequestSerial=0,linkIndexCache=null,controlIntent=null,controlIntentSerial=0,sceneReference=null;
const cleanup=[],document=ownerDocument,window=ownerDocument.defaultView;
const activeElement=()=>root.getRootNode().activeElement||ownerDocument.activeElement;
const assetSource=name=>options.asset?.(name)||new URL('./assets/'+name,import.meta.url).href;
const asset=name=>production?'aux-asset:'+name:assetSource(name);
const listen=(target,name,fn)=>{target.addEventListener(name,fn);cleanup.push(()=>target.removeEventListener(name,fn));};
const requestAnimationFrame=fn=>window.requestAnimationFrame(()=>{if(!disposed)fn();});
const writeHTML=(target,html,patch=false)=>writeAuxiliaryHTML(target,html,{patch,resolveAsset:assetSource});
writeHTML(root,'<div id="app"></div><div id="overlay"></div><div id="toast" role="status" aria-live="polite"></div>');
let catalogStatus='loading',pendingLocation='',listTarget='',revealKey='';
let locationReference=null,preferredScreenId='',overviewLocations=[],locationCatalog=[],locationModeExplicit=false,lastNavView='';
let moduleScreenId='',followedFloor=null;
let locationPoints=[],locationFocus=0,locationFit=0,locationReload=0,fitFrame=null;
const defaultListCapacity=8,maxListCapacity=32;
let listCapacity=defaultListCapacity,listViewport=null;
const deviceStatistics={dimension:'type',page:0};
const listResizeObserver=new window.ResizeObserver(()=>requestAnimationFrame(fitDeviceList));
cleanup.push(()=>listResizeObserver.disconnect());
const storageKey=production?'powercomm.aux-appearance.v1':'powercomm.aux-review.v2';
const MODULES={overview:{label:'全站总览',icon:'home'},fire:{label:'火灾消防',icon:'fire',desc:'探测器 · 手报 · 分区状态'},security:{label:'安全防卫',icon:'security',desc:'门磁 · 入侵 · 防区状态'},monitoring:{label:'在线监测',icon:'chart',desc:'SF6 · 局放 · 设备量测'},environment:{label:'环境监控',icon:'environment',desc:'温湿度 · 空调 · 水浸'},lighting:{label:'灯光控制',icon:'lighting',desc:'照明回路 · 开关状态'},power:{label:'交直流电源',icon:'power',desc:'电源设备 · 电压 · 电流'},general:{label:'其他设备',icon:'devices',desc:'通用及其他设备'},water:{label:'给排水监控',icon:'drop',desc:'水位 · 水泵 · 排水状态'},alarms:{label:'告警中心',icon:'alarm'}};
if(production)Object.assign(MODULES,Object.fromEntries(auxiliarySections.map(section=>[section.id,section])));
let SITES=options.demo?.SITES||snapshot.sites,DEVICES=options.demo?.DEVICES||snapshot.devices,ALARMS=options.demo?.ALARMS||snapshot.alarms;
const NAV_STYLES={
 segmented:{label:'简洁分段',desc:'直线分隔与内缩选中线'},
 angled:{label:'细长斜切',desc:'斜切边角与底部细线'},
 capsule:{label:'悬浮胶囊',desc:'圆角按钮与柔和层次'},
 circuit:{label:'科技折线',desc:'折角轮廓与连接节点'}
};
const APPEARANCE_PRESETS={
 light:{label:'浅色简洁',desc:'浅灰底色与蓝色细线，适合日常查看',navStyle:'angled',cardStyle:'summary'},
 dark:{label:'深色监控',desc:'石墨底色与清晰对比，适合长时间值守',navStyle:'segmented',cardStyle:'summary'},
 tech:{label:'科技蓝大屏',desc:'深海蓝与青蓝边线，突出站区和设备',navStyle:'segmented',cardStyle:'illustrated'}
};
const state={linkedRequest:0,linkedOpen:false,linkedPage:0,linkedReturn:null,topology:emptyTopologyFilters(),topologyOpen:false,professional:emptyProfessionalFilters(),professionalOpen:false,page:0,search:'',slotPage:0,site:production?Object.keys(SITES)[0]:'north',view:'overview',modules:production?Object.fromEntries(Object.entries(SITES).map(([id,site])=>[id,[...site.modules]])):{north:[...SITES.north.modules],south:[...SITES.south.modules]},floor:1,region:'all',mode:'map',defaultModuleMode:'map',moduleModes:{},abnormal:false,selected:null,drawer:null,offline:false,controlValues:{},controlFeedback:'',controlResults:{},controlOutcome:'success',controlDensity:'standard',powerMode:'mains',placements:{},trendPeriod:'8h',homeSearch:'',homeExpanded:null,homeDiagram:null,overviewLayout:'station',overviewScope:'station',overviewModule:'all',envOverviewFilter:'all',environmentType:'all',equipmentCategory:'all',appearance:null,projectThemes:production?Object.fromEntries(Object.keys(SITES).map(id=>[id,'tech'])):{north:'light',south:'light'},appearanceOpen:false,presentation:false};
const controlFavorites={};
try{const stored=JSON.parse(window.localStorage.getItem('powercomm.aux-review.v2.favorites')||'{}');for(const [key,ids] of Object.entries(stored))if(/^(north|south):(light|air|pump|dehumidifier|heater)$/.test(key)&&Array.isArray(ids))controlFavorites[key]=ids.filter(id=>typeof id==='string').slice(0,100);}catch{}
let controlPicker=null;
const equipmentControl={type:'air',selected:{},feedback:{},shortcuts:{}};
let homePanels=['light','air'];
let homeRealtimeView={};
let integratedStations=[],homePreference='';
function preferStation3D(){
 return integratedStations.includes(state.site)&&(!homePreference||homePreference==='spatial');
}
let spatialView='',siteDevices=null,siteTarget='',siteLookup;
let homeControlStatus={};
const localOperations=createLocalOperationJournal();
const lightingTrials=new Map();
let incidentContext=null;
let controlConfirmation=null;
let pendingDeviceIds=[];
const stationWorkspace={regionKey:null,site:'',tab:'summary',showAllDevices:false,birdseyeEquipmentId:'',birdseyeFilter:'all'};
listen(root,'click',event=>{
 if(incidentContext&&event.target.closest('[data-incident-drawer]')&&event.target.closest('[data-equipment-run],[data-equipment-adjust],[data-demo-control]'))incidentContext.returnTo=true;
 if(incidentContext&&event.target.closest('[data-action="close"]')&&!event.target.closest('[data-incident-drawer]'))incidentContext.returnTo=false;
});
let reviewWorkbench=null;
let presentationGeneration=0,ownsFullscreen=false,presentationPending=0;
const $=s=>root.querySelector(s),icon=(name,cls='')=>`<img src="${asset(name+'.svg')}" alt="" class="icon ${cls}" aria-hidden="true">`;
const esc=v=>String(v).replace(/[&<>"']/g,c=>({'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;',"'":'&#39;'}[c]));
const site=()=>SITES[state.site]||{name:snapshot?.projectName||'工程',code:'',modules:[]};
function linkContext(id){if(!linkIndexCache||linkIndexCache.devices!==DEVICES)linkIndexCache={devices:DEVICES,index:createMonitoringLinkIndex(DEVICES),contexts:new Map()};const key=JSON.stringify([state.site,state.modules[state.site],id]);if(!linkIndexCache.contexts.has(key))linkIndexCache.contexts.set(key,monitoringLinkContext(linkIndexCache.index,id,{stationId:state.site,enabledModules:state.modules[state.site]}));return linkIndexCache.contexts.get(key);}
function monitoringLinkAction(device){const total=options.linkedMonitoring&&device?linkContext(device.id).items.length:0;return total?`<button class="button" data-linked-monitoring="${esc(device.id)}">关联监视（${total}）</button>`:'';}
function currentDevices(module){if(production){const list=DEVICES.filter(d=>d.stationId===state.site);return module?(auxiliarySections.some(section=>section.id===module)?sectionDevices(list,module,state.modules[state.site]):list.filter(d=>state.modules[state.site].includes(d.module)&&d.module===module&&sectionForDevice(d)===sectionForModule(module))):list;}let ds=(state.controlDensity==='dense'?expandControlDemoDevices(DEVICES):DEVICES).filter(d=>state.modules[state.site].includes(d.module));if(state.site==='south')ds=ds.filter(d=>['t1','t3','ac1','w1','p1','level1'].includes(d.id));ds=ds.map(d=>({...d,...state.placements[state.site+':'+d.id],...state.controlValues[state.site+':'+d.id]}));return module?ds.filter(d=>d.module===module):ds;}
function currentAlarms(){
 const ids=new Set(currentDevices().map(d=>d.id));
 return ALARMS.flatMap(alarm=>{
  if(!alarm.equipmentIds)return ids.has(alarm.device)?[alarm]:[];
  const matches=alarm.equipmentIds.filter(id=>ids.has(id));
  return matches.length?[{...alarm,device:matches[0]}]:[];
 });
}
function deviceById(id){return currentDevices().find(d=>d.id===id);}
function effectiveStatus(d){if(production)return d.status;if(state.offline||d.type==='ups'&&state.powerMode==='unknown')return 'offline';if(d.type==='ups'&&state.powerMode==='battery')return 'warning';return dataQuality(d).valid?d.status:'offline';}
function sourceClock(d){
 if(!production)return sourceTimeText(d);
 if(d.sourceTime==='缺失'&&d.receivedTime&&d.receivedTime!=='—'&&d.receivedTime!=='缺失')
  return '源时间缺失 · 接收 '+compactPointTime(d.receivedTime);
 return d.sourceTime;
}
function receiveClock(d){return production?d.receivedTime:d.receivedTime?.match(/\d{2}:\d{2}:\d{2}/)?.[0]||'待同步';}
function currentQuality(d){if(production)return {valid:d.status!=='offline',label:d.status==='offline'?'待同步':'良好',code:d.status==='offline'?'unknown':'good'};return dataQuality(d.type==='ups'&&state.powerMode==='unknown'?{...d,quality:'unknown'}:d,state.offline);}
function qualityBadge(d){const quality=production?{label:d.readings?.find(row=>row.current)?.quality||'待同步',tone:'neutral'}:currentQuality(d);return badge(quality.label,quality.tone);}
function deviceSignal(d){if(production)return d.value;return d.type==='ups'?(state.powerMode==='battery'?'电池供电':'在线双变换'):d.value;}
function statusBadge(d){if(production)return badge(d.statusLabel,d.status==='normal'?'':d.status==='offline'?'neutral':d.status==='danger'?'danger':'warning');const s=effectiveStatus(d);return badge(s==='normal'?'正常':s==='offline'?'数据未知':s==='danger'?'告警':'异常',s==='normal'?'':s==='offline'?'neutral':s==='danger'?'danger':'warning');}
function badge(text,tone=''){return `<span class="badge ${tone}">${esc(text)}</span>`;}
function button(text,action,ic,cls=''){return `<button class="button ${cls}" data-action="${action}">${ic?icon(ic):''}${text}</button>`;}
function notify(text){if(disposed)return;$('#toast').textContent=text;$('#toast').classList.add('visible');clearTimeout(notify.timer);notify.timer=setTimeout(()=>$('#toast').classList.remove('visible'),3300);}
function saveReview(){if(production){try{window.localStorage.setItem(storageKey,JSON.stringify({appearanceSchema:3,appearance:state.appearance,overviewSchema:3,overviewLayout:state.overviewLayout,defaultModuleMode:state.defaultModuleMode,moduleModes:state.moduleModes,homePanels}));return true;}catch{return false;}}try{window.localStorage.setItem(storageKey,JSON.stringify({placementSchema:2,moduleSchema:2,modules:state.modules,placements:state.placements,overviewLayout:state.overviewLayout,moduleModes:state.moduleModes,defaultModuleMode:state.defaultModuleMode,appearance:state.appearance,projectThemes:state.projectThemes}));return true;}catch{return false;}}
function loadReview(){if(production){loadAppearance();return;}try{const p=JSON.parse(window.localStorage.getItem(storageKey)||'null');if(!p)return;if(['cards','map'].includes(p.defaultModuleMode))state.defaultModuleMode=p.defaultModuleMode;if(p.moduleModes&&typeof p.moduleModes==='object')for(const m of SITES.north.modules){if(['cards','map'].includes(p.moduleModes[m]))state.moduleModes[m]=p.moduleModes[m];}if(p.projectThemes&&['north','south'].every(k=>Object.hasOwn(APPEARANCE_PRESETS,p.projectThemes[k])))state.projectThemes=p.projectThemes;if(p.appearance&&Object.hasOwn(APPEARANCE_PRESETS,p.appearance.theme)&&Object.hasOwn(NAV_STYLES,p.appearance.navStyle)&&['summary','illustrated'].includes(p.appearance.cardStyle))state.appearance=p.appearance;if(['cards','station'].includes(p.overviewLayout))state.overviewLayout=p.overviewLayout;if(p.moduleSchema===2&&p.modules&&['north','south'].every(k=>Array.isArray(p.modules[k])&&p.modules[k].every(m=>SITES[k].modules.includes(m))))state.modules=p.modules;if(p.placements&&typeof p.placements==='object')for(const [key,pos] of Object.entries(p.placements)){const [siteId,id]=p.placementSchema===2?key.split(':'):['north',key];const d=DEVICES.find(d=>d.id===id);if(!Object.hasOwn(SITES,siteId)||!d||!pos||!Number.isFinite(pos.x)||!Number.isFinite(pos.y)||pos.x<5||pos.x>95||pos.y<5||pos.y>95)continue;const floor=[1,2].includes(pos.floor)?pos.floor:d.floor;state.placements[siteId+':'+id]={x:pos.x,y:pos.y,floor,room:placement?.room(floor,pos.x,pos.y)||d.room,placed:pos.placed!==false&&!!placement?.room(floor,pos.x,pos.y)};}}catch{}}
// Keep the stored 'cards' mode compatible; every module now renders it as a list.
function preferredModuleMode(v){return state.moduleModes[v]||state.defaultModuleMode;}
function setDefaultModuleMode(mode){
 if(!['cards','map'].includes(mode))return;
 state.defaultModuleMode=mode;state.moduleModes={};
 if(isModuleView()){state.mode=mode;state.region='all';state.selected=null;}
 saveReview();render();refreshAppearancePanel();
 root.querySelector(`[data-appearance-view="${mode}"]`)?.focus({preventScroll:true});
}
function openSharedAlarms(){
 if(snapshot.preview){notify('草稿预览不读取运行告警。');return;}
 const device=state.drawer&&deviceById(state.drawer);
 if(!device)closeOverlay();
 if(options.onOpenAlarms)options.onOpenAlarms(device?{
  projectId:snapshot.projectId,revisionId:snapshot.revisionId,name:deviceDisplayName(device),
  points:device.readings.map(row=>row.pointId).filter(Boolean)
 }:null);
 else if(options.onOpenOpsView)options.onOpenOpsView('alarms');
 else notify('请从运行监控打开告警中心。');
}
function setView(v,deviceId,scope={}){
 siteLookup?.abort();siteTarget=scope.siteTarget||'';
 pendingLocation='';
 listTarget=scope.revealDevice?deviceId:'';
 state.homeDiagram=null;
 if(v==='alarms'){openSharedAlarms();return;}
 const original=v;
 if(production){
  locationPoints=[];locationReference=null;locationFocus++;
  v=deviceId?sectionForDevice(deviceById(deviceId)||{module:v}):sectionForModule(v);
  if(!['overview',...auxiliarySections.map(section=>section.id)].includes(v))v='overview';
 }else if(v!=='overview'&&!state.modules[state.site].includes(v))v='overview';
 const carryMode=production&&!spatialView&&scope.followModuleView&&isModuleView()&&isModuleView(v)?state.mode:'';
 const stationHome=v==='overview'&&scope.followModuleView&&preferStation3D();
 if(stationHome){state.overviewLayout='station';state.overviewScope='station';state.overviewModule='all';}
 spatialView=scope.spatial||(stationHome?'overview':'');
 const followScreenId=carryMode==='map'?moduleScreenId:'';
 preferredScreenId=scope.screenId||'';
 followedFloor=followScreenId?{screenId:followScreenId,focus:locationFocus}:null;
 moduleScreenId=preferredScreenId||followScreenId;
 stationWorkspace.regionKey=null;state.equipmentCategory=production&&v==='monitoring'&&equipmentCategories.includes(original)?original:'all';
 state.view=v;state.page=0;state.search='';state.region=scope.region||'all';state.environmentType=scope.environmentType||'all';state.abnormal=false;
 deviceStatistics.page=0;
 state.mode=scope.mode||carryMode||preferredModuleMode(v);locationModeExplicit=!!scope.mode||carryMode==='map';
 state.floor=deviceId?deviceById(deviceId)?.floor||1:1;state.selected=deviceId||null;state.drawer=null;
 if(!production)window.location.hash=v;
 render();closeOverlay();root.querySelector('main')?.scrollTo({top:0,behavior:'instant'});
}
function titleDescription(){if(production)return state.view==='overview'?site().name:(MODULES[state.view]?.desc||'设备状态与量测');return {overview:site().name,environment:'按区域查看环境量测与设备状态',fire:'按楼层定位探测器、手报与异常设备',security:'按位置查看门磁、防区状态与近期事件',monitoring:'查看设备在线量测、数据质量与监测状态',lighting:'按区域查看照明回路与开关状态',water:'查看水位、排水泵与运行状态',alarms:'按设备定位异常，保留发生与确认状态'}[state.view];}
function isModuleView(view=state.view){return ['environment','fire','security','monitoring','lighting','water','power','general'].includes(view);}
function usesMapLayout(){return isModuleView()&&state.mode==='map';}
function hasLocationMap(){return usesMapLayout()||state.view==='overview'&&!!root.querySelector('[data-aux-overview-root]');}
function selectLocationDevice(id){
 if(!hasLocationMap()||(id===null?state.selected===null:!deviceById(id)))return;
 state.selected=id;locationFocus++;render();
}
// A map selection can arrive before the room directory is mounted. Consume
// it only when its row exists, never on subsequent real-time value refreshes.
function revealSelected(){
 const id=state.selected;
 if(!id){revealKey='';return;}
 const table=isModuleView()&&state.mode==='cards';
 const key=JSON.stringify([locationFocus,id,state.view,table,spatialView,locationReference?.roomKey,locationReference?.illustrated]);
 if(revealKey===key)return;
 const row=root.querySelector(table?'.aux-device-list tr[aria-current=true]':'.aux-position-sidebar [data-select-device][aria-pressed=true]');
 if(!row||(table?row.dataset.domKey:row.dataset.selectDevice)!==id)return;
 revealKey=key;
 requestAnimationFrame(()=>{
  if(disposed||revealKey!==key||state.selected!==id||!row.isConnected)return;
  const box=row.closest(table?'.table-wrap':'.device-side-list');
  if(!box)return;
  const bounds=box.getBoundingClientRect(),item=row.getBoundingClientRect();
  const header=table?box.querySelector('thead').getBoundingClientRect().height:0;
  if(item.top<bounds.top+header||item.bottom>bounds.bottom)
   box.scrollTop+=item.top-bounds.top-(bounds.height-item.height-header)/2;
  if(table&&(item.top<0||item.bottom>window.innerHeight))row.scrollIntoView({block:'center',inline:'nearest'});
 });
}
function showDeviceList(id){
 const device=deviceById(id);
 if(!device||snapshot.preview)return;
 if(state.view==='overview'){
  state.topology=emptyTopologyFilters();state.professional=emptyProfessionalFilters();
  setView(device.module,id,{mode:'cards',revealDevice:true});
  return;
 }
 if(!allFiltered().some(item=>item.id===id))return;
 spatialView='';locationReference=null;locationPoints=[];locationFocus++;
 state.mode='cards';state.selected=id;listTarget=id;render();
}
async function locateListedDevice(id,sceneOnly=false){
 if(snapshot.preview||!isModuleView()||!allFiltered().some(item=>item.id===id))return;
 const device=deviceById(id);
 siteLookup?.abort();pendingLocation='';
 if(!sceneOnly&&catalogStatus==='loading'){pendingLocation=id;notify('正在读取设备位置…');return;}
 const entry=!sceneOnly&&deviceDrawing(locationCatalog,state.site,id,moduleScreenId);
 if(!sceneOnly&&!entry&&!device.spatialInstanceId){
  const lookup=new AbortController(),focus=locationFocus;
  siteLookup=lookup;
  const stationId=state.site,{projectId,revisionId}=snapshot;
  const outdated=()=>disposed||lookup.signal.aborted||focus!==locationFocus||stationId!==state.site||
    projectId!==snapshot.projectId||revisionId!==snapshot.revisionId||!allFiltered().some(d=>d.id===id);
  try{
   const {readSite}=await import('../spatial/site-model.mjs');
   const {model}=await readSite({projectId,revisionId,stationId,published:true,signal:lookup.signal});
   if(outdated())return;
   if(model?.anchors.some(anchor=>anchor.equipmentId===id)){
    state.overviewScope='station';state.overviewLayout='station';state.overviewModule='all';
    setView('overview',undefined,{spatial:'overview',siteTarget:id});
    return;
   }
  }catch(error){
   if(outdated())return;
   if(error.status===401){options.onSessionExpired?.();return;}
   notify('现场模型位置未能核对。');
  }
 }
 if(!entry&&!(spatialEnabled(state.view,state.modules[state.site])&&(device.spatialInstanceId||sceneModel(device)))){
  notify(catalogStatus==='error'?'位置目录不可用，请刷新后重试。':'该设备尚未定位，也没有匹配的三维模型。');return;
 }
 preferredScreenId=entry?.screenId||'';moduleScreenId=preferredScreenId;followedFloor=null;
 locationReference=null;locationPoints=[];locationFocus++;locationModeExplicit=true;
 state.selected=id;state.mode='map';spatialView=entry?'':state.view;
 if(entry)options.showFloor3D?.();
 render();
}
listen(root,'click',event=>{
 if(!production||snapshot.preview)return;
 const scene=event.target.closest('[data-device-scene]');
 if(scene){locateListedDevice(scene.dataset.deviceScene,true);return;}
 const floor=event.target.closest('[data-locate-floor]');
 if(floor){locateListedDevice(floor.dataset.locateFloor);return;}
 const link=event.target.closest('[data-show-in-list]');
 if(link){showDeviceList(link.dataset.showInList);return;}
 const row=event.target.closest('.aux-device-list tr[data-dom-key]');
 if(row&&!event.target.closest('button,a,input,select')&&window.getSelection()?.isCollapsed!==false)
  locateListedDevice(row.dataset.domKey);
});
function toggleLiveRow(row){
 const id=row.dataset.selectDevice;
 const selected=row.getAttribute('aria-pressed')==='true';
 selectLocationDevice(selected?null:id);
}
function dismissOverviewLocation(){
 const button=root.querySelector('[data-clear-overview-location]');
 if(!button)return false;
 button.click();return true;
}
function runtimeReviewTools(){return `<details class="cfg-runtime-tools"><summary class="button">${icon('list')}运维作业</summary><div class="cfg-runtime-tools-menu"><button data-review-route="inspectionPlans">${icon('list')}巡检管理</button><button data-review-route="reportPlans">${icon('chart')}报表中心</button><button data-review-route="accessGrants">${icon('door')}通行管理</button></div></details>`;}
function pendingControlButton(){const count=pendingCount();return `<button class="button v2-pending-trigger ${count?'has-pending':''}" data-pending-open aria-label="待核查操作 ${count} 项">${icon('list')}待核查 <b>${count}</b></button>`;}
let backendMenuTooltipDismissed=false;
function backendMenuButton(className='button',disabled=false,{action='scenarios',label='后台菜单'}={}){
 return `<span class="aux-backend-menu-trigger" ${backendMenuTooltipDismissed?'data-tooltip-dismissed':''}>
  <button type="button" class="${className}" data-action="${action}" aria-label="${label}" aria-haspopup="dialog" aria-describedby="aux-backend-menu-tooltip" ${disabled?'disabled':''}>${icon('list')}</button>
  <span id="aux-backend-menu-tooltip" role="tooltip" class="aux-backend-menu-tooltip">${label}</span>
 </span>`;
}
function enableBackendMenuTooltip(event){
 const trigger=event.target.closest('.aux-backend-menu-trigger[data-tooltip-dismissed]');
 if(!trigger||trigger.contains(event.relatedTarget))return;
 backendMenuTooltipDismissed=false;
 delete trigger.dataset.tooltipDismissed;
}
listen(root,'pointerover',enableBackendMenuTooltip);
listen(root,'focusin',enableBackendMenuTooltip);
function dismissBackendMenuTooltip(event){
 if(event.key!=='Escape'||$('#overlay').children.length)return;
 const trigger=$('.aux-backend-menu-trigger:not([data-tooltip-dismissed]):is(:hover,:has(> button:focus-visible))');
 if(!trigger)return;
 backendMenuTooltipDismissed=true;
 trigger.dataset.tooltipDismissed='';
 event.preventDefault();
 event.stopPropagation();
}
document.addEventListener('keydown',dismissBackendMenuTooltip,true);
cleanup.push(()=>document.removeEventListener('keydown',dismissBackendMenuTooltip,true));
// One monitoring masthead serves the overview and every subsystem in windowed and fullscreen modes.
function homeClock(){return new Intl.DateTimeFormat('sv-SE',{year:'numeric',month:'2-digit',day:'2-digit',hour:'2-digit',minute:'2-digit',second:'2-digit',hour12:false}).format(new Date());}
function renderHomeHeader(){
 const overview=state.view==='overview';
 const title=overview?(snapshot.projectName||site().name):MODULES[state.view]?.label||'辅控运行监控';
 const preview=!!snapshot.preview;
 const canOpenMenu=!production||homeMenuGroups().length>0||(!preview&&!!options.onOpenOpsView);
 return `<header class="aux-home-masthead">
  <time data-home-clock aria-label="本机时间">${homeClock()}</time>
  <h1 title="${esc(title)}">${esc(title)}</h1>
  <div class="aux-home-header-end">
   ${backendMenuButton('button aux-home-icon-button',!canOpenMenu,preview?{action:'home-menu',label:'监控设置'}:undefined)}
   <button type="button" class="button aux-home-icon-button appearance-trigger" data-action="appearance" aria-label="外观设置" aria-haspopup="dialog" title="外观设置">${icon('palette')}</button>
   <button class="button aux-home-icon-button presentation-trigger" data-action="enter-presentation" aria-label="${state.presentation?'退出全屏':'全屏展示'}" aria-pressed="${state.presentation}" title="${state.presentation?'退出全屏':'全屏展示'}">${icon('expand')}<span class="presentation-trigger-label">${state.presentation?'退出全屏':'全屏'}</span></button>
  </div>
 </header>`;
}
function homeMenuGroups(){
 const groups=[
  {id:'operations',label:'运行',items:[
   {action:'project-picker',label:'工程与站点',symbol:'home',available:options.hasProjectPicker||Object.keys(SITES).length>1},
  ]},
  {id:'settings',label:'配置与账户',items:[
   {action:'config',label:'工程配置',symbol:'gear',available:options.onOpenEngineering},
   {action:'placement',label:'位置配置',symbol:'pin',available:state.view==='overview'&&options.canEditPlacement&&options.onOpenEngineering},
   {action:'account',label:'当前账户',symbol:'user',available:!snapshot.preview&&options.onOpenWorkspaces},
  ]},
 ];
 return groups.map(group=>({...group,items:group.items.filter(item=>item.available)})).filter(group=>group.items.length);
}
function openHomeMenu(){
 const groups=homeMenuGroups();
 if(!groups.length)return;
 modal('监控工作区',`<div class="aux-monitor-menu">${groups.map(({id,label,items})=>`<section aria-labelledby="monitor-menu-${id}">
  <h3 id="monitor-menu-${id}">${label}</h3><div class="config-rows">${items.map(item=>`<button type="button" class="config-row" data-action="${item.action}">${icon(item.symbol)}${item.label}</button>`).join('')}</div>
 </section>`).join('')}</div>`);
}
const homeClockTimer=window.setInterval(()=>{const clock=root.querySelector('[data-home-clock]');if(clock)clock.textContent=homeClock();},1000);
cleanup.push(()=>window.clearInterval(homeClockTimer));
function renderStandaloneHeader(){return `<header class="topbar"><div class="brand"><img src="${asset('brand.png')}" alt="PowerComm"><div class="brand-name">PowerComm<span>SCADA · 辅控监测</span></div></div><nav class="workspace" aria-label="工作区"><button class="${reviewWorkbench?.workspace==='engineering'?'':'active'}" data-action="workspace-ops">运行监控</button><button class="${reviewWorkbench?.workspace==='engineering'?'active':''}" data-action="config" ${production&&!options.onOpenEngineering?'disabled':''}>工程配置</button><button data-action="${production?'diagnostics':'scenarios'}" ${production&&!options.onOpenDiagnostics?'disabled':''}>调试维护</button></nav><div class="top-right">${production?`<button class="demo-tag" data-action="project-picker">${snapshot.preview?'草稿预览 · ':''}${esc(snapshot.projectName||site().name)}</button>`:'<span class="demo-tag">首页评审 v2 · 演示数据</span><a class="v2-original-link" href="/prototypes/aux-control-review/#overview" target="_blank" rel="noopener">查看原版</a>'}${!production?pendingControlButton():''}<button class="button appearance-trigger" data-action="appearance" aria-label="选择界面外观" title="${APPEARANCE_PRESETS[resolvedAppearance().theme].label}"><span class="appearance-swatch" aria-hidden="true"></span><span>外观</span></button>${production?backendMenuButton('button aux-home-icon-button',snapshot.preview):button('演示场景','scenarios','eye')}<button class="button presentation-trigger" data-action="enter-presentation" aria-label="${state.presentation?'退出全屏':'全屏展示'}" aria-pressed="${state.presentation}" title="${state.presentation?'退出全屏':'全屏展示'}">${icon('expand')}<span class="presentation-trigger-label">${state.presentation?'退出全屏':'全屏'}</span></button>${production?`<button class="top-user" data-action="account"><div class="avatar">${esc((options.userName||'运').slice(0,1))}</div><span>${esc(options.userName||(snapshot.preview?'工程预览':'运行用户'))}</span></button>`:'<div class="top-user"><div class="avatar">运</div><span>运行查看员</span></div>'}</div></header><div class="presentation-controls" ${state.presentation?'':'hidden'}>${!production?pendingControlButton():''}<button class="button presentation-exit" data-action="exit-presentation" aria-label="退出全屏">${icon('expand')}退出全屏</button></div>`;}
function renderHeader(){if(!reviewWorkbench?.active)return renderHomeHeader();if(!options.embeddedShell)return renderStandaloneHeader();return `<header class="topbar embedded-business-toolbar"><button class="button appearance-trigger" data-action="appearance">${icon('grid')}外观</button>${backendMenuButton('button aux-home-icon-button')}<button class="button presentation-trigger" data-action="enter-presentation" aria-label="全屏展示" aria-pressed="${state.presentation}">${icon('expand')}<span class="presentation-trigger-label">全屏</span></button></header><div class="presentation-controls" ${state.presentation?'':'hidden'}><button class="button presentation-exit" data-action="exit-presentation">退出全屏</button></div>`;}
function monitorFooter(deviceList){
 if(!production)return `<div class="bottom-note"><span>${site().code} · 数据快照 2026-10-14 09:42:18 · 全部设备、告警与位置为演示</span><span>PowerComm / 辅控首页评审 · v2</span></div>`;
 if(state.view==='overview'||(deviceList&&!snapshot.preview))return '';
 const status=`<span title="${esc(snapshot.revisionId)}">${snapshot.preview?'草稿预览 · 待发布':'已发布工程'}</span>`;
 return `<div class="bottom-note">${status}${deviceList?'':'<span>PowerComm / 辅控运行监控</span>'}</div>`;
}
function render(layout=true){
 const regionPane=root.querySelector('.station-region-content'),regionScrollKey=regionPane?.dataset.domKey,regionScroll=regionPane?.scrollTop||0;
 const lightScroll=root.querySelector('.v2-control-regions')?.scrollTop||0;
 applyAppearance(layout);
 if(!production&&reviewWorkbench?.active){writeHTML($('#app'),`${renderHeader()}${reviewWorkbench.html()}`);if(layout)applyPresentation();return;}
 const module=isModuleView(),map=usesMapLayout(),deviceList=production&&module&&!map;
 writeHTML($('#app'),`${renderHeader()}<main class="main ${module?'module-workspace':''} ${map?'map-workspace':''} ${deviceList?'device-list-workspace':''} ${state.view==='overview'&&state.overviewLayout==='cards'?'card-overview-workspace':''}" tabindex="-1">
  ${state.view==='overview'?'':`<div class="context-row aux-module-toolbar" aria-label="${esc(MODULES[state.view].label)}筛选与视图"><div class="heading-actions">${module?moduleToolbar():''}</div></div>`}
  ${production&&snapshot.message?`<div class="notice offline-banner aux-monitor-notice"><span role="status">${esc(snapshot.message)}</span>${snapshot.canRetryData?'<button type="button" class="link-button aux-monitor-retry" data-action="refresh" aria-label="重试读取监控数据">重试</button>':''}</div>`:''}
  ${state.offline?`<div class="notice offline-banner">${icon('offline')}演示连接中断 · 当前显示末次读数，实时状态未知，模块与设备继续保留。</div>`:''}
  ${renderContent()}${monitorFooter(deviceList)}
 </main>${renderBottomNav()}`,production);
 if(production){
  const viewport=root.querySelector('.aux-device-list>.table-wrap');
  if(viewport!==listViewport){
   listResizeObserver.disconnect();listViewport=viewport;
   if(viewport)listResizeObserver.observe(viewport);
  }
  connectRendered();
  revealSelected();
  if(lastNavView!==state.view){
   lastNavView=state.view;
   const nav=root.querySelector('.bottom-navigation'),active=nav?.querySelector('[aria-current=page]');
   if(nav&&active&&nav.scrollWidth>nav.clientWidth){const left=active.getBoundingClientRect().left-nav.getBoundingClientRect().left+nav.scrollLeft;nav.scrollLeft=left-(nav.clientWidth-active.clientWidth)/2;}
  }
 }else{
  keepEquipmentSelectionVisible();
  const list=root.querySelector('.v2-control-regions');if(list)list.scrollTop=lightScroll;
  const nextRegion=root.querySelector('.station-region-content');if(nextRegion&&nextRegion.dataset.domKey===regionScrollKey)nextRegion.scrollTop=regionScroll;
 }
 if(layout)applyPresentation();
}
function isNativeFullscreen(){return document.fullscreenElement===appearanceRoot||appearanceRoot.getRootNode().fullscreenElement===appearanceRoot;}
function applyPresentation(){
 const target=appearanceRoot,native=isNativeFullscreen(),active=state.presentation||native;
 target.dataset.presentation=String(state.presentation);target.dataset.nativeFullscreen=String(native);
 for(const trigger of root.querySelectorAll('.presentation-trigger')){
  const label=active?'退出全屏':'全屏展示';
  trigger.setAttribute('aria-label',label);trigger.setAttribute('aria-pressed',String(active));trigger.title=label;
  trigger.disabled=presentationPending>0;
  const text=trigger.querySelector('.presentation-trigger-label');if(text)text.textContent=active?'退出全屏':'全屏';
 }
 for(const controls of root.querySelectorAll('.presentation-controls'))controls.hidden=!active;
 for(const exit of root.querySelectorAll('.presentation-exit')){exit.hidden=!active;exit.disabled=presentationPending>0;}
 scheduleFit();
}
function focusPresentationControl(){if($('#overlay').children.length)return;(root.querySelector(state.presentation?'.presentation-exit':'.presentation-trigger')||root.querySelector('.aux-home-masthead .presentation-trigger'))?.focus({preventScroll:true});}
async function enterPresentation(){
 if(presentationPending)return;
 if(state.presentation||isNativeFullscreen()){await exitPresentation();return;}
 const generation=++presentationGeneration;presentationPending++;state.presentation=true;closeOverlay();applyPresentation();
 try{
  if(!document.fullscreenEnabled||typeof appearanceRoot.requestFullscreen!=='function'){notify('已进入窗口内展示；点击“退出全屏”或按 Esc 返回。');return;}
  await appearanceRoot.requestFullscreen({navigationUI:'hide'});
  if(generation!==presentationGeneration||!state.presentation){if(isNativeFullscreen()&&typeof document.exitFullscreen==='function')await document.exitFullscreen();return;}
  ownsFullscreen=isNativeFullscreen();
  notify(ownsFullscreen?'已进入全屏展示；点击“退出全屏”或按 Esc 返回。':'已进入窗口内展示；点击“退出全屏”或按 Esc 返回。');
 }catch{
  if(generation===presentationGeneration&&state.presentation){ownsFullscreen=isNativeFullscreen();notify('当前浏览器未允许系统全屏，已进入窗口内展示；点击“退出全屏”或按 Esc 返回。');}
 }finally{presentationPending--;applyPresentation();focusPresentationControl();}
}
async function exitPresentation(){
 ++presentationGeneration;presentationPending++;applyPresentation();
 try{
  if(isNativeFullscreen()){
   ownsFullscreen=true;
   try{if(typeof document.exitFullscreen==='function')await document.exitFullscreen();else throw new Error('fullscreenUnavailable');}
   catch{state.presentation=isNativeFullscreen();if(state.presentation)notify('暂未退出系统全屏，请按 Esc 退出。');return;}
  }
  ownsFullscreen=false;state.presentation=false;
 }finally{presentationPending--;applyPresentation();focusPresentationControl();}
}
listen(document,'fullscreenchange',event=>{
 if(event.composedPath().some(node=>node.classList?.contains('aux-location')))return;
 if(isNativeFullscreen()){if(state.presentation)ownsFullscreen=true;}
 else if(ownsFullscreen){ownsFullscreen=false;state.presentation=false;++presentationGeneration;}
 applyPresentation();focusPresentationControl();
});

function resolvedAppearance(){const theme=state.projectThemes[state.site]||(production?'tech':'light');return state.appearance||{theme,navStyle:APPEARANCE_PRESETS[theme].navStyle,cardStyle:APPEARANCE_PRESETS[theme].cardStyle};}
function applyAppearance(layout=true){const p=resolvedAppearance(),root=appearanceRoot;const home=state.view==='overview'&&!reviewWorkbench?.active;root.dataset.homeOverview=String(home);const masthead=!reviewWorkbench?.active;root.dataset.monitorMasthead=String(masthead);const host=root.getRootNode()?.host;if(host){host.dataset.homeOverview=String(home);host.dataset.monitorMasthead=String(masthead);}options.onAppearance?.(p);for(const [key,value] of Object.entries({theme:p.theme,navStyle:p.navStyle,cardStyle:p.cardStyle}))if(root.dataset[key]!==value)root.dataset[key]=value;const scheme=p.theme==='light'?'light':'dark';if(root.style.colorScheme!==scheme)root.style.colorScheme=scheme;const trigger=root.querySelector('.appearance-trigger:not(.aux-home-icon-button)');if(trigger&&trigger.title!==APPEARANCE_PRESETS[p.theme].label)trigger.title=APPEARANCE_PRESETS[p.theme].label;if(layout)scheduleFit();}
function setAppearancePreset(theme){if(!Object.hasOwn(APPEARANCE_PRESETS,theme))return;const p=APPEARANCE_PRESETS[theme];state.appearance={theme,navStyle:p.navStyle,cardStyle:p.cardStyle};saveReview();applyAppearance();refreshAppearancePanel();root.querySelector(`[data-appearance-preset="${theme}"]`)?.focus({preventScroll:true});}
function setAppearanceVariant(key,value){
 const valid=key==='navStyle'?Object.keys(NAV_STYLES):['summary','illustrated'];if(!valid.includes(value))return;
 const previewCards=key==='cardStyle'&&state.view==='overview'&&state.overviewLayout!=='cards',panelScroll=$('#appearance-body')?.scrollTop||0;
 state.appearance={...resolvedAppearance(),[key]:value};if(previewCards)state.overviewLayout='cards';saveReview();
 if(previewCards)render();else applyAppearance();refreshAppearancePanel();const body=$('#appearance-body');if(body)body.scrollTop=panelScroll;
 root.querySelector(`[data-appearance-${key==='navStyle'?'nav':'card'}="${value}"]`)?.focus({preventScroll:true});
}
function previewModuleCards(){const panelScroll=$('#appearance-body')?.scrollTop||0;state.overviewLayout='cards';saveReview();setView('overview');openAppearance();const body=$('#appearance-body');if(body)body.scrollTop=panelScroll;root.querySelector(`[data-appearance-card="${resolvedAppearance().cardStyle}"]`)?.focus({preventScroll:true});}

function homePanelSettings(){
 return `<fieldset class="appearance-home-panels"><legend>模块显示</legend><div class="appearance-home-panel-options">${HOME_PANELS.map(({type,label,icon:assetName})=>`<label>${icon(assetName)}<span>${label}</span><input type="checkbox" data-home-panel="${type}" ${homePanels.includes(type)?'checked':''}></label>`).join('')}</div></fieldset>`;
}
listen(root,'change',({target})=>{
 const type=target.dataset.homePanel;
 if(!HOME_PANELS.some(panel=>panel.type===type))return;
 homePanels=HOME_PANELS.map(panel=>panel.type).filter(id=>id===type?target.checked:homePanels.includes(id));
 if(!saveReview())notify('模块显示偏好暂无法保存到本浏览器。');
 if(state.view==='overview')render(false);
});

function appearanceBody(){const a=resolvedAppearance();return `${homePanelSettings()}<div class="appearance-section-label">整套外观预设</div><div class="appearance-presets">${Object.entries(APPEARANCE_PRESETS).map(([id,t])=>`<button class="appearance-preset ${a.theme===id?'selected':''}" data-appearance-preset="${id}" aria-pressed="${a.theme===id}"><span class="theme-preview" data-preview-theme="${id}" aria-hidden="true"><i class="preview-header"></i><span class="preview-cards"><i></i><i></i><i></i><i></i></span><span class="preview-footer"><i></i><i></i><i></i></span></span><span class="preset-copy"><strong>${t.label}</strong>${id==='tech'?'<span class="appearance-default-mark">默认</span>':''}<small>${t.desc}</small><em>${NAV_STYLES[t.navStyle].label} / ${t.cardStyle==='summary'?'数据摘要':'设备图示'}</em></span><span class="preset-check">${icon(a.theme===id?'check':'plus')}</span></button>`).join('')}</div><div class="appearance-section-label appearance-custom-label">单独调整</div><div class="appearance-option-row"><div><strong>底部导航</strong></div><div class="appearance-segments appearance-nav-options" role="group" aria-label="底部导航样式">${Object.entries(NAV_STYLES).map(([v,n])=>`<button data-appearance-nav="${v}" aria-pressed="${a.navStyle===v}" class="${a.navStyle===v?'active':''}"><span class="nav-option-preview" data-preview-nav="${v}" aria-hidden="true">${'<i></i>'.repeat(9)}</span><strong>${n.label}</strong><small>${n.desc}</small></button>`).join('')}</div></div><div class="appearance-option-row"><div><strong>模块卡片样式</strong></div><div class="appearance-segments" role="group" aria-label="模块卡片样式">${[['summary','数据摘要'],['illustrated','设备图示']].map(([v,label])=>`<button data-appearance-card="${v}" aria-pressed="${a.cardStyle===v}" class="${a.cardStyle===v?'active':''}">${label}</button>`).join('')}</div>${state.view!=='overview'?button('预览卡片总览','appearance-card-preview','grid','appearance-card-preview'):''}</div><div class="appearance-option-row"><div><strong>子页面默认视图</strong><small>从总览进入时采用模块偏好，直接切换子模块时沿用当前视图</small></div><div class="appearance-segments" role="group" aria-label="子页面默认视图">${[['map','位置视图'],['cards','设备列表']].map(([v,label])=>`<button data-appearance-view="${v}" aria-pressed="${state.defaultModuleMode===v}" class="${state.defaultModuleMode===v?'active':''}">${label}</button>`).join('')}</div></div><div class="appearance-status-note"><span class="dot"></span>正常<span class="dot red"></span>告警<span class="dot amber"></span>异常<span class="dot gray"></span>未知<small>所有主题使用相同的状态语义</small></div>`;}
function refreshAppearancePanel(){const body=$('#appearance-body');if(body)writeHTML(body,appearanceBody());}
function openAppearance(){state.drawer=null;state.appearanceOpen=true;openOverlay(`<section class="drawer appearance-panel" role="dialog" aria-modal="true" aria-labelledby="appearance-title"><div class="drawer-head"><div><h2 id="appearance-title">界面外观</h2><p class="small muted">切换即生效，自动保存到本浏览器</p></div><button class="close" data-action="close" aria-label="关闭外观面板">${icon('close')}</button></div><div id="appearance-body" class="appearance-body">${appearanceBody()}</div><div class="appearance-footer"><button id="appearance-default" class="button" data-action="appearance-default">跟随工程默认</button><button class="button primary" data-action="close">完成</button><p>当前工程默认：${APPEARANCE_PRESETS[state.projectThemes[state.site]].label}</p></div></section>`);}
function moduleIllustration(m){const shapes={
 fire:'<path d="M42 26h32v45H42z" fill="var(--surface)"/><path d="M47 32h22v12H47z" fill="var(--blue-soft)"/><path d="M51 49h4m6 0h4m-14 7h4m6 0h4"/><path d="M48 71v6h20v-6"/><ellipse cx="88" cy="64" rx="13" ry="5" fill="var(--surface)"/><path d="M75 64v7q13 7 26 0v-7M84 69h8"/>',
 security:'<path d="m37 29 28 5-3 17-28-5z" fill="var(--surface)"/><path d="m62 37 11 4-2 9-10-1M47 48v14h-7m7-3h13"/><path d="M74 34h22v43H74z" fill="var(--surface)"/><path d="M79 40h12v30H79z" fill="var(--blue-soft)"/><path d="M88 56v5"/>',
 monitoring:'<path d="M29 25h62v41H29z" fill="var(--surface)"/><path d="M35 31h50v27H35z" fill="var(--blue-soft)"/><path d="m40 48 8-5 8 9 10-17 6 9h8M54 66v8m12-8v8m-20 0h28"/>',
 environment:'<path d="M35 33a6 6 0 0 1 12 0v26a10 10 0 1 1-12 0z" fill="var(--surface)"/><path d="M41 40v25m8-27h5m-5 9h5m-5 9h5"/><circle cx="41" cy="67" r="4" fill="currentColor"/><path d="M65 28h30v46H65z" fill="var(--surface)"/><path d="M71 35h18m-18 5h18m-18 21h18m-18 5h18"/><circle cx="80" cy="51" r="6" fill="var(--blue-soft)"/>',
 lighting:'<path d="M53 79V29q0-7 7-7h19"/><path d="m69 22 17-1 9 9H66z" fill="var(--surface)"/><path d="M45 79h16M72 37l-3 9m12-9v9m9-9 3 9"/><path d="M23 49h20v26H23z" fill="var(--surface)"/><path d="M29 55h8v8h-8z" fill="var(--blue-soft)"/><path d="M29 69h8"/>',
 water:'<path d="M32 29h28v47H32z" fill="var(--surface)"/><path d="M36 59h20v13H36z" fill="var(--blue-soft)"/><path d="M60 58h13v-8h17v22H73V58M80 50V37h13"/><path d="M94 45q-10 11-3 15 9 2 3-15z" fill="var(--blue-soft)"/><path d="M39 38h14m-14 8h14"/>'
 };return `<svg viewBox="0 0 120 100" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><path d="m10 75 50-18 50 18-50 18z" fill="var(--blue-soft)" stroke="none" opacity=".65"/><path d="m10 75 50 18 50-18v6l-50 18-50-18z" fill="currentColor" stroke="none" opacity=".12"/>${shapes[m]||shapes.monitoring}</svg>`;}
function renderBottomNav(){
 const visible=state.modules[state.site],devices=currentDevices(),alarms=production?ALARMS:currentAlarms();
 const modules=production?auxiliarySections.map(section=>section.id):['environment','monitoring','fire','security','lighting','water','power','general'].filter(v=>visible.includes(v));
 const middle=Math.ceil(modules.length/2),left=modules.slice(0,middle),right=modules.slice(middle);
 const navItem=v=>{
  const scoped=production?moduleAlarms(alarms,devices,v):alarms.filter(a=>deviceById(a.device)?.module===v);
  const pending=scoped.filter(isPendingAlarm),count=pending.length;
  let label=MODULES[v].label;
  if(production&&count){
   const totals={active:0,recovered:0,unknown:0};
   for(const alarm of pending)totals[moduleAlarmState(alarm)]++;
   const parts=[`待确认告警 ${count} 条`];
   if(totals.active)parts.push(`发生中 ${totals.active} 条`);
   if(totals.recovered)parts.push(`已恢复未确认 ${totals.recovered} 条`);
   if(totals.unknown)parts.push(`状态待同步 ${totals.unknown} 条`);
   label+=' · '+parts.join(' · ');
  }
  const action=MODULES[v].deferred?'disabled title="尚未接入"':`data-view="${v}"${production&&count?` title="${esc(label)}"`:''}`;
  return `<button class="bottom-module ${state.view===v?'active':''}" ${action} aria-label="${esc(label)}" ${state.view===v?'aria-current="page"':''}><span class="bottom-item-icon">${icon(MODULES[v].icon)}${count?`<b class="bottom-badge" aria-label="${count}条待确认告警">${count}</b>`:''}</span><span class="bottom-item-label">${MODULES[v].label}${MODULES[v].deferred?'<small class="bottom-item-state">未接入</small>':''}</span></button>`;
 };
 return `<footer class="bottom-navigation"><nav class="bottom-nav-shell" aria-label="辅控模块导航"><div class="bottom-nav-group left">${left.map(navItem).join('')}</div><button class="bottom-overview ${state.view==='overview'?'active':''}" data-view="overview" aria-label="全站总览" ${state.view==='overview'?'aria-current="page"':''}><span class="overview-item-icon">${icon('home')}</span><span class="overview-item-copy"><strong>全站总览</strong><small>总览 / 鸟瞰</small></span></button><div class="bottom-nav-group right">${right.map(navItem).join('')}</div></nav></footer>`;
}
function spatialHost(){
 return `<div data-aux-spatial-root="${spatialView}" data-dom-key="spatial:${esc(state.site)}:${spatialView}"></div>`;
}
function spatialTab(kind,label){
 if(!production||snapshot.preview)return '';
 return `<button type="button" class="${spatialView===kind?'active':''}" aria-pressed="${spatialView===kind}" data-spatial-open="${kind}">${label}</button>`;
}
function leaveSpatial(message){
 if(!spatialView)return;
 if(spatialView!=='overview'){state.mode='cards';state.page=0;}
 else homePreference='station';
 spatialView='';
 render();
 notify(message);
}
listen(root,'click',event=>{
 if(!production||snapshot.preview)return;
 const kind=event.target.closest('[data-spatial-open]')?.dataset.spatialOpen;
 if(kind){siteLookup?.abort();pendingLocation='';}
 if(!kind||kind===spatialView&&!(kind==='overview'&&state.overviewScope!=='station'))return;
 if(kind==='overview'){
  homePreference='spatial';
  state.overviewLayout='station';state.overviewScope='station';
  setView('overview',undefined,{spatial:kind});
 }else if(spatialEnabled(kind,state.modules[state.site])){
  if(state.view===kind){
   locationReference=null;locationPoints=[];locationFocus++;locationModeExplicit=true;
   spatialView=kind;state.mode='map';render();
  }else setView(kind,undefined,{mode:'map',spatial:kind});
 }
});
function overviewSwitch(){
 const cards=!state.homeDiagram&&state.overviewLayout==='cards',station=!state.homeDiagram&&!spatialView&&state.overviewLayout==='station';
 return `<div class="overview-viewbar"><div class="tabs overview-tabs" role="group" aria-label="全站总览视图">
  <button type="button" data-overview-layout="cards" class="${cards?'active':''}" aria-pressed="${cards}">分系统总览</button>
  <button type="button" data-overview-layout="station" class="${station?'active':''}" aria-pressed="${station}">站区鸟瞰</button>
  ${spatialTab('overview','三维站区')}
 </div><span class="small muted">${state.overviewLayout==='cards'?'按子系统比较状态与异常':'以现场位置为中心，快速定位异常设备'}</span></div>`;
}
function renderContent(){if(production&&state.view==='linkage')return `<section class="panel aux-module-empty" aria-label="联动接入状态"><div class="panel-head"><h2>联动方案与执行记录</h2>${badge('尚未接入','neutral')}</div><div class="empty"><p>本工程尚未接入联动方案与执行记录。</p><p>接入后可在这里查看触发条件、执行动作和结果。</p></div></section>`;if(state.view==='overview')return overview();if(isModuleView())return moduleDeviceList();return overview();}
function stat(label,value,unit,foot,ic,tone=''){return `<section class="stat"><div class="stat-top"><span>${label}</span><span class="stat-icon">${icon(ic)}</span></div><div class="stat-value ${tone}">${value}<span>${unit}</span></div><div class="stat-foot">${foot}</div></section>`;}
function cardOverview(){
 const ds=currentDevices(),as=currentAlarms();
 const temperatures=currentDevices('environment').filter(d=>d.type==='sensor').slice(0,2),moduleCount=state.modules[state.site].length;
 return `<div class="card-dashboard" data-module-count="${moduleCount}">
 <div class="overview-grid"><section class="panel overview-modules-panel"><div class="panel-head"><h2>子系统状态</h2><button class="link-button" data-review-route="project">配置模块 ${icon('arrow')}</button></div><div class="module-grid">${state.modules[state.site].map(moduleCard).join('')||'<div class="empty" style="grid-column:1/-1">当前未配置监测模块，可在工程设置中选择。</div>'}</div></section>
 <section class="panel overview-alarms-panel"><div class="panel-head"><h2>待处理告警</h2><button class="link-button" data-view="alarms">查看全部 ${icon('arrow')}</button></div><div class="alarm-list">${rankIncidentAlarms(summarizeAuxiliaryAlarms(as).pending).slice(0,4).map(alarm=>alarmItem(alarm)).join('')||(production&&(!snapshot.alarmReady||snapshot.alarmUncertain)?'<div class="empty">告警状态待同步</div>':'<div class="empty">当前无待确认告警</div>')}</div><div class="alarm-list-footer">确认保留发生状态，不代表设备已恢复。</div></section>${moduleCount<=3?overviewSparseMeasurements(ds):''}</div>
 ${moduleCount>3&&temperatures.length?`<section class="panel overview-trend-summary"><div class="trend-summary-title"><strong>环境温度</strong><span>点击量测查看趋势</span></div>${temperatures.map(d=>`<button class="trend-summary-reading ${effectiveStatus(d)}" data-device="${d.id}"><span>${esc(deviceDisplayName(d))}</span><strong class="${effectiveStatus(d)==='warning'?'text-amber':''}">${Number.isFinite(d.temperature)?esc(d.temperature)+'<small>℃</small>':'—'}</strong><label>${Number.isFinite(d.temperature)?(effectiveStatus(d)==='offline'?'末次读数 · 待同步':'当前温度'):(d.card?.type?.id==='generic'?'未绑定温度角色':d.exactNumericOnly&&!d.card?.sample?.unknown?'精确数值见设备详情':'温度数据待同步')} · ${sourceClock(d)}</label>${icon('chart')}</button>`).join('')}</section>`:''}</div>`;
}
function overviewSparseMeasurements(ds){
 const measurements=ds.filter(d=>['sensor','quantity'].includes(d.type));
 const priority={danger:0,warning:1,offline:2,normal:3};
 const ranked=(measurements.length?measurements:ds).slice().sort((a,b)=>priority[effectiveStatus(a)]-priority[effectiveStatus(b)]);
 const rows=state.modules[state.site].map(m=>ranked.find(d=>d.module===m)).filter(Boolean);
 for(const d of ranked)if(rows.length<4&&!rows.includes(d))rows.push(d);
 rows.sort((a,b)=>priority[effectiveStatus(a)]-priority[effectiveStatus(b)]);
 const title=measurements.length?'关键量测':'设备状态';
 return `<section class="panel overview-measurements-panel"><div class="panel-head"><h2>${title}</h2><span class="small muted">${rows.length?'已配置设备 · 点击查看详情':'随工程配置显示'}</span></div><div class="overview-measurements-list">${rows.map(d=>{
  const s=effectiveStatus(d),measured=['sensor','quantity'].includes(d.type);
  return `<button class="overview-measurement-item ${s}" data-device="${d.id}"><span class="overview-measurement-main"><strong>${esc(deviceDisplayName(d))}</strong><small>${esc(MODULES[d.module].label)} / ${esc(d.room)}</small></span><span class="overview-measurement-value ${s==='danger'?'text-red':s==='warning'?'text-amber':''}">${measured?esc(deviceReadingText(d)):s==='offline'?'未知':esc(deviceSignal(d)??'—')}</span><span class="overview-measurement-meta">${s==='offline'?(measured?'末次值':'末次：'+esc(deviceSignal(d)??'—'))+' · '+sourceClock(d)+' · 待同步':'源时间 '+sourceClock(d)}</span></button>`;
 }).join('')||'<div class="overview-measurements-empty">当前未配置监测模块。选择模块后，这里显示相应设备状态与量测。</div>'}</div>${!rows.length?`<button class="link-button overview-measurements-config" data-review-route="project">配置模块 ${icon('arrow')}</button>`:''}</section>`;
}
function moduleCard(m){
 const list=currentDevices(m),ab=list.filter(d=>['warning','danger'].includes(effectiveStatus(d))).length,o=list.filter(d=>effectiveStatus(d)==='offline').length;
 return `<button class="module-card" data-view="${m}"><div class="module-illustration" aria-hidden="true">${moduleIllustration(m)}</div><div class="module-top"><span class="module-icon">${icon(MODULES[m].icon)}</span><h3>${MODULES[m].label}</h3>${badge(o===list.length?'数据未知':ab?'有异常':o?'部分未知':production?'数据可用':'正常',o===list.length?'neutral':ab?'warning':o?'neutral':'')}</div><div class="module-desc">${MODULES[m].desc}</div><div class="module-footer"><span><b>${list.length}</b>设备</span><span><b class="${ab?'text-amber':''}">${ab}</b>异常</span><span><b>${o}</b>未知</span>${icon('arrow','arrow-icon')}</div>${moduleInsight(m,list)}</button>`;
}
function moduleInsight(m,list){if(production)return productionInsight(list);
 const unknown=list.filter(d=>effectiveStatus(d)==='offline').length;
 let label='运行摘要',copy='暂无已配置设备',tone='';
 if(list.length&&unknown===list.length){label='数据质量';copy=list.length+' 台设备待同步 · 保留末次读数';tone='muted';}
 else if(m==='lighting'){copy=list.filter(d=>d.value==='开启'&&effectiveStatus(d)!=='offline').length+' 回路开启 · '+list.filter(d=>d.value==='关闭'&&effectiveStatus(d)!=='offline').length+' 回路关闭';}
 else if(m==='water'){const level=list.find(d=>d.type==='quantity');copy='水位 '+(level?level.value+' '+level.unit:'—')+' · '+list.filter(d=>d.type==='pump'&&d.value==='运行').length+' 泵运行';}
 else if(m==='monitoring'){const sf=list.find(d=>d.id==='sf6'),oil=list.find(d=>d.id==='oil1');label='关键量测';copy=[sf?'SF6 '+sf.value+' '+sf.unit:'',oil?'油温 '+oil.value+' '+oil.unit:''].filter(Boolean).join(' · ')||list[0]?.name||copy;}
 else {const d=list.find(d=>effectiveStatus(d)==='danger')||list.find(d=>effectiveStatus(d)==='warning')||list.find(d=>effectiveStatus(d)==='offline')||list[0];if(d){const status=effectiveStatus(d);label=status==='normal'?'关键量测':status==='offline'?'数据质量':'当前关注';tone=status==='danger'?'text-red':status==='warning'?'text-amber':status==='offline'?'muted':'';copy=deviceDisplayName(d)+' · '+(status==='offline'?'数据未知':d.type==='sensor'?d.temperature+'℃':deviceSignal(d));}}
 return `<div class="module-insight"><span>${label}</span><strong class="${tone}">${esc(copy)}</strong></div>`;
}
function alarmItem(a,{birdseye=false,stale=false}={}){
 const d=deviceById(a.device),multiple=a.equipmentIds?.length>1;
 const title=multiple?esc(a.record.rule.pointId):esc(deviceDisplayName(d));
 const location=multiple?'多个关联设备':production?esc(d.room):`控制楼 / ${d.floor}F / ${esc(d.room)}`;
 const status=a.state==='active'?(stale?'告警发生':'发生中'):'已恢复';
 const contents=`<span class="alarm-symbol">${icon(stale||a.severity==='neutral'?'offline':'warning')}</span><span><div class="alarm-item-title">${title} · ${esc(a.title)}</div><div class="alarm-item-sub">${stale?'末次记录 · ':''}${status} · ${a.ack?'已确认':'未确认'} · ${location}</div></span><span class="alarm-item-time">${stale?'待同步':esc(a.time)}</span>`;
 if(stale)return `<div class="alarm-item is-stale">${contents}</div>`;
 const action=options.onLocateAlarm&&a.record?`data-alarm-location="${esc(a.id)}"`:birdseye?`data-birdseye-alarm="${esc(a.id)}"`:production?`data-locate="${esc(a.device)}"`:`data-incident="${esc(a.id)}"`;
 return `<button class="alarm-item" ${action}>${contents}</button>`;
}
function trendChart(id,_dual=false,mini=false){
 if(production)return mini?'':historyLink(deviceById(id));
 const device=DEVICES.find(item=>item.id===id);
 return renderTemperatureHistory(device,{period:state.trendPeriod,mini,currentKnown:!!device&&currentQuality(device).valid&&effectiveStatus(device)!=='offline',esc});
}
function deviceDisplayName(d){return d.displayName||d.name;}
function deviceLocationText(d){const location=d.locationContext;return location?location.source==='unknown'?'区域待配置':location.label+' · '+location.sourceLabel:d.room;}
function deviceCode(d){if(production)return d.code||d.id;return d.name.match(/\b(?:S|M)\d+\b/)?.[0]||d.id.toUpperCase();}
function devicePointSlots(d){if(production)return d.readings.map(r=>({label:r.label,pointId:r.pointId}));const labels=d.type==='sensor'?['温度','湿度']:[d.type==='quantity'?'量测':'状态'];return labels.map((label,i)=>({label,pointId:`${site().code} / P-${d.id.toUpperCase()}-0${i+1}`}));}
function telemetryReadings(d){
 if(production)return d.readings.slice(0,4);
 if(d.type==='sensor')return [{value:d.temperature,unit:'℃',label:'温度'},{value:d.humidity,unit:'%',label:'湿度'}];
 if(d.type==='quantity')return [{value:d.value,unit:d.unit||'',label:'量测'}];
 return [];
}
function deviceReadingText(d){const readings=telemetryReadings(d);return readings.length?readings.map(r=>(r.value??'—')+(r.unit&&!['℃','%'].includes(r.unit)?' ':'')+r.unit).join(' · '):deviceSignal(d);}
function telemetryMarker(d,readings){const unknown=effectiveStatus(d)==='offline';return `<span class="marker-telemetry"><span class="marker-telemetry-head"><span class="marker-code">${deviceCode(d)}</span>${state.selected===d.id?`<span class="marker-name">${esc(deviceDisplayName(d))}</span>`:''}</span><span class="marker-values">${readings.map(r=>`<span class="marker-reading" aria-label="${r.label}"><strong>${esc(r.value??'—')}</strong><small>${esc(r.unit)}</small></span>`).join('')}</span>${unknown?'<span class="marker-quality">末次值 · 待同步</span>':''}</span>`;}
function roomGroupMarkup(group){
 const hint=group.excess>0?badge('超 '+group.excess+'℃','warning'):group.abnormal?badge(group.abnormal+' 异常','warning'):group.unknown?badge(group.unknown+' 未知','neutral'):'';
 const reading=group.peak===null?'数据待同步':'最高 '+Number(group.peak.toFixed(1))+'℃';
 const quality=group.unknown&&group.peak!==null?' · '+group.unknown+'台未知':'';
 return `<button class="incident-room-group ${group.status}" style="left:${group.x}%;top:${group.y}%" data-env-region="${esc(group.floor+':'+group.room)}" aria-label="查看${esc(group.room)}全部${group.total}台温湿度设备，${esc(reading)}，${group.abnormal}台异常，${group.unknown}台数据未知"><span>${icon('environment')}<strong>${esc(group.room)}</strong>${hint}</span><small>${group.total}台温湿度 · ${esc(reading)}${quality}</small></button>`;
}
function plan(ds,floor,editable=false){
 if(production)return `<div ${state.view==='overview'?'data-aux-overview-root':'data-aux-location-root'} data-dom-key="location:${esc(state.site)}:${state.view}:${state.overviewScope}"></div>`;
 ds=ds.filter(d=>d.placed!==false);
 const home=!editable&&state.view==='overview'&&state.overviewLayout==='station';
 const catalog=home?stationRegionCatalog():null;
 const visible=home?stationFloorLayer(ds,floor,catalog).visible:ds;
 const dense=!editable&&ds.length>=12,model=home?{individuals:visible,groups:[]}:editable?{individuals:ds,groups:[]}:densePlanGroups(ds,state.selected,effectiveStatus);
 return `<div class="site-plan ${editable?'editable':''} ${dense?'is-dense':''}" data-plan-floor="${floor}"><img src="${asset(`station-floor-${floor}.svg`)}" alt="控制楼${floor}层平面示意图">${editable?'<span class="layout-hint">拖动设备标记调整位置 · 仅保存原型副本</span>':''}${home?catalog.rooms.filter(region=>region.floor===floor&&region.position).map(region=>renderStationRoomMarker(region,stationRegionAPI())).join(''):model.groups.map(roomGroupMarkup).join('')}${model.individuals.map(d=>{
  const risk=home?catalog.building.businessAlarms.find(alarm=>alarm.device===d.id):null,unknown=effectiveStatus(d)==='offline';
  const status=risk?.severity||effectiveStatus(d),select=!editable&&(usesMapLayout()||state.view==='overview'&&state.overviewLayout==='station'),expanded=!editable&&(state.selected===d.id||['danger','warning'].includes(status)),readings=select&&usesMapLayout()&&expanded?telemetryReadings(d):[];
  const side=d.y<12?'bottom':d.y>85?'top':d.x>80?'left':'right';
  return `<button class="plan-marker ${status} ${state.selected===d.id?'selected':''} ${d.y>85?'label-above':''} ${d.x>80?'label-left':''} ${readings.length?'has-telemetry':''}" style="left:${d.x}%;top:${d.y}%" ${select?`data-select-device="${esc(d.id)}" aria-pressed="${state.selected===d.id}"`:`data-device="${esc(d.id)}"`} ${readings.length?`data-telemetry-side="${side}"`:''} data-marker="${esc(d.id)}" data-label="${esc(deviceDisplayName(d))}" aria-label="${esc(deviceDisplayName(d))}，${unknown?'当前数据未知，末次记录 ':''}${esc(risk?.title||deviceReadingText(d))}">${icon(d.icon)}${home&&unknown?'<span class="station-marker-unknown">未知</span>':''}${editable?'':readings.length?telemetryMarker(d,readings):`<span class="marker-code">${esc(deviceCode(d))}</span>${state.selected===d.id&&!home?`<span class="marker-name">${esc(deviceDisplayName(d))}</span>`:''}`}</button>`;
 }).join('')}</div>`;
}
function legend(){return `<div class="map-legend"><span><span class="dot"></span>${production?'数据可用':'正常'}</span><span><span class="dot red"></span>告警</span><span><span class="dot amber"></span>异常</span><span><span class="dot gray"></span>数据未知</span></div>`;}
function moduleToolbar(){if(production)return productionToolbar();return `<div class="toolbar"><div class="tabs"><button class="${state.mode==='cards'?'active':''}" data-mode="cards">${icon('list')}设备列表</button><button class="${state.mode==='map'?'active':''}" data-mode="map">${icon('pin')}位置视图</button></div>${state.mode==='cards'?`<select class="filter-select" aria-label="筛选区域" data-change="region"><option value="all">全部区域</option>${[...new Set(currentDevices(state.view).map(d=>d.room))].map(r=>`<option value="${esc(r)}" ${state.region===r?'selected':''}>${esc(r)}</option>`).join('')}</select>`:''}<label class="check-label"><input type="checkbox" data-change="abnormal" ${state.abnormal?'checked':''}>只看异常与未知</label><div class="toolbar-right"><span class="small muted">${currentDevices(state.view).length} 台已配置设备</span>${state.mode==='map'?button('调整位置','placement','edit'):''}${button('刷新','refresh','refresh')}</div></div>`;}
function filteredDevices(){return currentDevices(state.view).filter(d=>(state.region==='all'||d.room===state.region||state.view==='environment'&&d.locationContext?.key===state.region)&&(!state.abnormal||effectiveStatus(d)!=='normal'));}
function selectedDeviceSummary(d){if(production)return productionSelected(d);if(!d)return `<section class="panel map-selected-panel"><div class="panel-head"><h2>设备摘要</h2></div><div class="selected-device-body empty">本层没有符合筛选条件的设备</div></section>`;const unknown=effectiveStatus(d)==='offline';return `<section class="panel map-selected-panel"><div class="panel-head"><h2>所选设备</h2>${statusBadge(d)}</div><div class="selected-device-body"><strong class="selected-device-title">${esc(deviceDisplayName(d))}</strong><div class="selected-device-location">${production?esc(d.room):`控制楼 / ${production?esc(d.room):`${d.floor}F / ${esc(d.room)}`} `}  · ${deviceCode(d)}${d.placed===false?' · 未放置':''}</div><div class="selected-device-signal">${unknown?`<span class="reading-label">末次读数</span>`:''}<strong>${esc(deviceReadingText(d))}</strong></div><div class="selected-device-quality"><span class="dot ${unknown?'gray':''}"></span>${esc(currentQuality(d).label)}${unknown?'，当前业务状态未知':''}</div><div class="selected-device-time">${unknown?'末次源时间':'源时间'} ${sourceClock(d)}</div><div class="incident-selected-actions"><button class="button" data-device="${d.id}">${icon('eye')}查看设备详情</button>${incidentForDevice(currentAlarms().filter(alarm=>alarm.state==='active'||!alarm.ack),d.id)?`<button class="button primary" data-incident-device="${esc(d.id)}">判断与处理</button>`:''}</div></div></section>`;}
function mapPanel(){if(production)return productionMap();const ds=filteredDevices().filter(d=>d.floor===state.floor),all=currentDevices(state.view).filter(d=>d.floor===state.floor);if(!ds.some(d=>d.id===state.selected))state.selected=(ds.find(d=>effectiveStatus(d)==='danger')||ds.find(d=>effectiveStatus(d)!=='normal')||ds[0])?.id||null;const selected=ds.find(d=>d.id===state.selected);return `<div class="map-layout"><section class="panel map-canvas-panel"><div class="panel-head"><div class="floor-tabs"><button class="${state.floor===1?'active':''}" data-floor="1">控制楼 · 一层</button><button class="${state.floor===2?'active':''}" data-floor="2">控制楼 · 二层</button></div><div class="map-controls"><span class="badge blue">${state.floor===1?'F1':'F2'}</span>${button('适应画面','fit','expand')}</div></div><div class="map-body"><div class="plan-top-note"><span>同区域温湿度聚合显示 · 点击标记或清单查看单设备</span><span>示意布局</span></div>${plan(ds,state.floor)}${legend()}</div><div class="map-summary"><span><b>${all.filter(d=>d.placed!==false).length} / ${all.length}</b>已放置 / 本层设备</span><span><b>${all.filter(d=>['danger','warning'].includes(effectiveStatus(d))).length}</b>异常</span><span><b>${all.filter(d=>effectiveStatus(d)==='offline').length}</b>数据未知</span></div></section><aside class="map-sidebar"><section class="panel map-device-panel"><div class="panel-head"><h2>本层设备</h2><span class="small muted">${ds.length} 台</span></div><div class="device-side-list">${ds.map(d=>`<button class="device-side-item ${state.selected===d.id?'selected':''}" data-select-device="${d.id}" aria-pressed="${state.selected===d.id}"><span class="device-code">${deviceCode(d)}</span><span><strong>${esc(deviceDisplayName(d))}</strong><small>${d.placed===false?'未放置 · ':''}${esc(d.room)} · ${effectiveStatus(d)==='offline'?'末次值：'+esc(deviceReadingText(d)):esc(deviceReadingText(d))}</small></span>${statusBadge(d)}</button>`).join('')||'<div class="empty">本层没有符合条件的设备</div>'}</div></section>${selectedDeviceSummary(selected)}${['fire','security'].includes(state.view)?moduleEventsPanel():''}</aside></div>`;}
function moduleListSignal(d){
 if(!production)return deviceReadingText(d);
 if(d.card.sample.unknown)return '未知';
 if(d.card.type.id==='generic')return locationDevicePresentation(d).fields.map(field=>field.label+'：'+field.value).join(' · ')||'—';
 return d.card.type.roles.filter(role=>role.bound).map(role=>{
  if(!role.current)return role.name+'未知';
  if(role.type==='singlePoint')return typeof role.value==='boolean'?(role.value?role.on:role.off):'未知';
  const value=typeof role.value==='number'?Number(role.value.toFixed(2)):role.value;
  return role.name+'：'+value+(role.unit||'');
 }).join(' · ')||'—';
}
function moduleDeviceList(){
 const configured=production?currentDevices(state.view):[];
 if(spatialView===state.view)return productionMap();
 if(production&&state.mode==='map'&&!configured.length)return `<section class="panel empty aux-module-empty">本工程尚未配置${esc(MODULES[state.view].label)}设备。</section>`;
 if(state.mode==='map')return mapPanel();
 const matches=production?allFiltered():[];
 const page=production?deviceListPage(matches):null,devices=page?.devices??filteredDevices();
 const rows=devices.map(device=>{
  const loading=production&&snapshot.availabilityPending&&!snapshot.message&&device.status==='offline'&&
   device.readings.some(row=>row.pointId)&&device.readings.every(row=>row.receivedTime==='—');
  const location=device.locationContext;
  const place=location?.source==='directory'?location.label:deviceLocationText(device);
  const sceneButton=production&&!snapshot.preview&&spatialEnabled(state.view,state.modules[state.site])&&(device.spatialInstanceId||sceneModel(device))
   ?`<button data-device-scene="${esc(device.id)}" title="在子系统三维场景中查看">三维</button>`:'';
  const qualifier=production?'':`<small>${esc(device.id.toUpperCase())} · ${esc(DEVICE_TYPE_LABELS[device.type]||'设备')}</small>`;
  return `<tr data-dom-key="${esc(device.id)}" ${production&&!snapshot.preview?`data-locatable aria-current="${state.selected===device.id}"`:''}>
   <td><strong>${esc(deviceDisplayName(device))}</strong>${qualifier}</td>
   <td>${production?esc(place):`${device.floor}F / ${esc(device.room)}`}</td>
   <td>${loading?'读取中…':effectiveStatus(device)==='offline'?'未知':esc(moduleListSignal(device))}</td>
   <td>${loading?'—':statusBadge(device)}</td><td>${loading?'—':qualityBadge(device)}</td><td>${loading?'—':esc(sourceClock(device))}</td>
   <td><div class="table-actions"><button data-device="${esc(device.id)}">详情</button><button data-locate="${esc(device.id)}">定位</button>${sceneButton}</div></td>
  </tr>`;
 });
 const table=`<section class="panel${production?' aux-device-list':''}">
  <div class="table-wrap"><table aria-label="${MODULES[state.view].label}设备列表">
   <thead><tr><th>设备名称</th><th>所在位置</th><th>当前信号 / 量测</th><th>业务状态</th><th>数据质量</th><th>源时间</th><th>操作</th></tr></thead>
   <tbody>${rows.join('')||`<tr><td colspan="7" class="empty">${production&&!configured.length?'本子模块尚未配置设备':'当前筛选下没有设备'}</td></tr>`}</tbody>
  </table></div>${page?productionPager(page):''}
 </section>`;
 const statistics=production&&renderDeviceStatistics({configuredCount:configured.length,devices:matches,
  pageDevices:devices,allStates:deviceListLivePoints()!==null,view:deviceStatistics,escape:esc});
 return `${production?`<div class="aux-device-list-layout">${table}${statistics}</div>`:table}
  ${(!production||configured.length>0)&&['fire','security'].includes(state.view)?moduleEventsPanel():''}`;
}
function moduleEventsPanel(){return `<section class="panel module-events-panel"><div class="panel-head"><h2>${production?'关联告警':state.view==='security'?'近期安防事件':'近期消防事件'}</h2>${production?'':'<span class="small muted">演示事件记录</span>'}</div><div class="event-list">${moduleEvents().map(e=>`<div class="event-row"><span class="event-time">${esc(e.time)}</span><span><span class="dot ${e.tone}"></span></span><div class="event-copy">${esc(e.title)}<small>${esc(e.detail)}</small></div>${e.id?`<button class="link-button" ${e.alarmId&&options.onLocateAlarm?`data-alarm-location="${esc(e.alarmId)}"`:`data-locate="${esc(e.id)}"`} style="margin-left:auto">定位 ${icon('arrow')}</button>`:''}</div>`).join('')}</div></section>`;}
function moduleEvents(){if(production)return currentAlarms().filter(a=>sectionForDevice(deviceById(a.device)||{})===state.view).map(a=>({time:a.time,tone:a.severity==='danger'?'red':a.severity==='warning'?'amber':'gray',title:a.title,detail:a.state==='active'?'活动告警':'已恢复',id:a.device,alarmId:a.id}));return state.view==='security'?[{time:'09:38:06',tone:'amber',title:'门厅入口门磁 · 开启超时',detail:'控制楼一层 / 门厅 · 已连续开启 5 分钟',id:'s1'},{time:'09:33:06',tone:'gray',title:'门厅入口门磁 · 由关闭变为开启',detail:'采集事件 / 演示记录',id:'s1'},{time:'09:21:48',tone:'',title:'继保室门磁 · 由开启变为关闭',detail:'控制楼一层 / 继保室',id:'s2'}]:[{time:'09:41:32',tone:'red',title:'蓄电池室烟感 S03 · 烟雾告警',detail:'控制楼一层 / 蓄电池室 · 告警发生',id:'f3'},{time:'09:32:40',tone:'amber',title:'通信室烟感 S04 · 设备故障',detail:'已确认 / 告警仍在发生',id:'f4'},{time:'09:20:05',tone:'gray',title:'设备间烟感 S07 · 通信中断',detail:'控制楼二层 / 设备间 · 状态未知',id:'f8'}];}
function powerDiagram(){if(production)return ''; const mode=state.offline?'unknown':state.powerMode,unknown=mode==='unknown',battery=mode==='battery',on=c=>unknown?'unknown':c?'':'inactive';return `<svg viewBox="0 0 720 320" role="img" aria-label="${unknown?'供电路径未知':battery?'UPS 电池供电':'市电经 UPS 向负载供电'}的演示连接图"><defs><marker id="arrow-green" markerWidth="6" markerHeight="6" refX="5" refY="3" orient="auto"><path d="M0 0 L6 3 L0 6" fill="#43a892"/></marker></defs><path d="M153 139H272" class="power-wire ${on(!battery)}"/><path d="M429 139H550" class="power-wire ${on(true)}"/><path d="M153 117V48H601V117" class="power-wire inactive"/><text x="344" y="35" class="label">旁路 · ${unknown?'状态未知':'未投入'}</text><path d="M350 252V181" class="power-wire ${on(battery)}"/><circle cx="211" cy="139" r="4" fill="${unknown||battery?'#c9d2dd':'#43a892'}"/><circle cx="488" cy="139" r="4" fill="${unknown?'#c9d2dd':'#43a892'}"/><rect x="37" y="100" width="116" height="80" class="power-box ${!unknown&&!battery?'power-box-active':''}"/><text x="95" y="124" text-anchor="middle" class="source">市电输入</text><text x="95" y="155" text-anchor="middle" class="big">${unknown?'—':battery?'失电':'220.4'}</text><text x="95" y="171" text-anchor="middle" class="label">${unknown?'数据未知':battery?'输入失电':'V · 50.0 Hz'}</text><rect x="272" y="93" width="157" height="93" class="power-box ${!unknown?'power-box-active':''}"/><text x="350" y="119" text-anchor="middle" class="source">UPS 01</text><text x="350" y="149" text-anchor="middle" class="big">${unknown?'未知':battery?'电池供电':'在线运行'}</text><text x="350" y="172" text-anchor="middle" class="label">${unknown?'待重新同步':'双变换 · 10 kVA'}</text><rect x="550" y="100" width="116" height="80" class="power-box ${!unknown?'power-box-active':''}"/><text x="608" y="124" text-anchor="middle" class="source">通信负载</text><text x="608" y="155" text-anchor="middle" class="big">${unknown?'—':'49.3%'}</text><text x="608" y="171" text-anchor="middle" class="label">当前负载率</text><rect x="291" y="250" width="119" height="55" class="power-box ${battery?'power-box-active':''}"/><text x="350" y="272" text-anchor="middle" class="source">电池组</text><text x="350" y="293" text-anchor="middle" class="label">${unknown?'状态未知':battery?'供电中 · 电量 86%':'浮充 · 电量 98%'}</text><text x="207" y="163" text-anchor="middle" class="label">输入</text><text x="489" y="163" text-anchor="middle" class="label">输出</text><text x="365" y="222" class="label">直流支路</text></svg>`;}
function loadChart(){if(production)return ''; const points=Array.from({length:25},(_,i)=>`${30+i*17},${132-(44+Math.sin(i*.43)*4+i*.15)*1.2}`).join(' ');return `<svg class="chart" viewBox="0 0 470 155" role="img" aria-label="UPS 演示负载率趋势">${[25,50,75].map(v=>`<line x1="30" x2="450" y1="${132-v*1.2}" y2="${132-v*1.2}" class="chart-grid"/><text x="0" y="${135-v*1.2}" class="chart-label">${v}%</text>`).join('')}<polyline points="${points}" class="chart-path"/><text x="30" y="151" class="chart-label">02:00</text><text x="223" y="151" class="chart-label">06:00</text><text x="415" y="151" class="chart-label">10:00</text></svg>`;}
function power(){if(production)return ''; const unknown=state.offline||state.powerMode==='unknown',battery=state.powerMode==='battery',val=x=>unknown?'—':x;return `<div class="toolbar"><span class="filter-label">当前设备</span><select class="filter-select" aria-label="选择 UPS"><option>通信 UPS 01</option></select><span class="small muted">控制楼 / 一层 / 通信室</span><div class="toolbar-right"><span class="filter-label">演示状态</span><select class="filter-select" data-change="power-mode" aria-label="切换供电演示状态"><option value="mains" ${state.powerMode==='mains'?'selected':''}>市电供电</option><option value="battery" ${battery?'selected':''}>电池供电</option><option value="unknown" ${state.powerMode==='unknown'?'selected':''}>数据未知</option></select></div></div><div class="power-layout"><section class="panel"><div class="panel-head"><div><h2>供电连接示意</h2><div class="panel-subtitle">固定设备模板 · 状态由绑定点位驱动</div></div>${badge(unknown?'数据未知':battery?'电池供电':'市电供电',unknown?'neutral':battery?'warning':'')}</div><div class="power-map">${powerDiagram()}</div><div class="map-sub-info"><span><span class="dot ${unknown?'gray':''}"></span>${unknown?'未知路径停止着色':'绿色：当前供电路径'}</span><span><span class="dot gray"></span>虚线：${unknown?'未知支路':'未投入支路'}</span><button class="link-button" data-device="ups1" style="margin-left:auto">设备详情 ${icon('arrow')}</button></div></section><section class="panel"><div class="panel-head"><h2>UPS 运行参数</h2>${badge(unknown?'待同步':battery?'电池模式':'质量良好',unknown?'neutral':battery?'warning':'')}</div><div class="parameter-grid">${[['输入电压',val(battery?'0.0':'220.4'),'V'],['输出电压',val('220.1'),'V'],['负载率',val('49.3'),'%'],['电池电量',val(battery?'86':'98'),'%'],['电池电压',val(battery?'213.8':'218.6'),'V'],['输出频率',val('50.0'),'Hz']].map(([label,value,unit])=>`<div><label>${label}</label><div class="value">${value} <small>${unit}</small></div>${label==='负载率'||label==='电池电量'?`<div class="progress"><span style="width:${unknown?0:value}%"></span></div>`:''}</div>`).join('')}</div><div class="power-mode-note">${unknown?'当前供电状态未知，未用末次值推断路径。':battery?'电池供电状态由模式信号指定，演示预计续航 42 分钟。':'当前工作模式：在线双变换，旁路未投入。'}</div></section></div><div class="two-cols" style="margin-top:20px"><section class="panel"><div class="panel-head"><h2>负载率趋势</h2><span class="small muted">演示历史 · 近 8 小时</span></div><div class="trend-wrap">${loadChart()}</div></section><section class="panel"><div class="panel-head"><h2>设备运行记录</h2><span class="small muted">演示数据</span></div><div class="event-list"><div class="event-row"><span class="event-time">09:42:16</span><div class="event-copy">${unknown?'当前状态待同步':battery?'UPS 切换为电池供电':'UPS 在线模式正常'}<small>当前演示模式信号</small></div></div><div class="event-row"><span class="event-time">08:00:00</span><div class="event-copy">UPS 运行状态快照<small>通信 UPS 01 / 一层通信室</small></div></div></div></section></div>`;}
function openDevice(id){if(production){openProductionDevice(id);return;}const d=deviceById(id);if(!d)return;if(d.module==='monitoring'){openMonitoringDevice(d);return;}state.drawer=id;state.selected=id;render();const a=rankIncidentAlarms(currentAlarms().filter(a=>a.device===id&&a.state==='active'))[0];const unknown=effectiveStatus(d)==='offline';openOverlay(`<section class="drawer" role="dialog" aria-modal="true" aria-labelledby="device-dialog-title"><div class="drawer-head"><span class="module-icon">${icon(d.icon)}</span><div><h2 id="device-dialog-title">${esc(deviceDisplayName(d))}</h2><p class="small muted" style="margin-top:5px">${esc(site().name)} / ${production?esc(d.room):`控制楼 / ${production?esc(d.room):`${d.floor}F / ${esc(d.room)}`} `} ${d.placed===false?' · 未放置':''}</p></div><button class="close" data-action="close" aria-label="关闭设备详情">${icon('close')}</button></div><div class="drawer-body"><div class="drawer-status">${statusBadge(d)}<span class="small muted">设备 ID ${d.id.toUpperCase()}</span></div>${unknown?`<div class="notice offline-banner">${icon('offline')}当前状态未知，以下数值为末次读数。</div>`:''}<div class="drawer-readings">${d.type==='sensor'?`<div><div class="reading-value ${d.status==='warning'?'text-amber':''}">${esc(d.temperature)}<span class="reading-unit">℃</span></div><div class="reading-label">${unknown?'末次温度':'温度'}</div></div><div><div class="reading-value">${esc(d.humidity)}<span class="reading-unit">%</span></div><div class="reading-label">${unknown?'末次湿度':'相对湿度'}</div></div>`:`<div><div class="reading-value" style="font-size:24px">${unknown?'未知':deviceSignal(d)}${d.unit&&!unknown?`<span class="reading-unit">${d.unit}</span>`:''}</div><div class="reading-label">${unknown?'末次信号：'+d.value:'当前信号'}</div></div>`}</div>${a?`<div class="incident-detail-entry"><strong>${esc(a.title)}</strong><span>${a.ack?'已确认':'未确认'} · ${a.state==='active'?'发生中':'已恢复'}</span><button class="button primary" data-incident="${esc(a.id)}">判断与处理 ${icon('arrow')}</button></div>`:''}<dl class="facts"><div><dt>设备类别</dt><dd>${{sensor:'温湿度传感器',air:'空调',fan:'排风机',water:'水浸探测器',smoke:'烟雾探测器',manual:'手动报警信号',door:'门磁传感器',infrared:'红外探测器',ups:'不间断电源',quantity:'在线量测设备',light:'照明回路',pump:'排水泵'}[d.type]}</dd></div><div><dt>数据质量</dt><dd>${esc(currentQuality(d).label)}</dd></div><div><dt>源时间</dt><dd>2026-10-14 ${sourceClock(d)}</dd></div><div><dt>接收时间</dt><dd>2026-10-14 ${receiveClock(d)}</dd></div><div><dt>所属采集节点</dt><dd>Forward-BS-01 · 演示</dd></div><div><dt>配置版本</dt><dd>R12 · 演示</dd></div></dl>${d.type==='sensor'?`<div class="section-label" style="display:flex;justify-content:space-between;align-items:center">温度趋势<div class="tabs"><button data-trend="8h" class="${state.trendPeriod==='8h'?'active':''}">8 小时</button><button data-trend="24h" class="${state.trendPeriod==='24h'?'active':''}">24 小时</button></div></div>${trendChart(d.id)}<p class="small muted" style="margin-top:12px">温度上限 32℃ · 告警延时 30 秒 · 演示规则</p>`:''}<div class="section-label">点位绑定</div><dl class="facts">${devicePointSlots(d).map(slot=>`<div><dt>${slot.label}槽位</dt><dd>${esc(slot.pointId)}</dd></div>`).join('')}</dl>${a?`<div class="drawer-alarm"><h3>${esc(a.title)}</h3><p>发生于 ${esc(a.time)} · ${a.ack?'已确认':'未确认'} · 仍在发生</p>${!a.ack?button('查看告警中心','alarms-detail','alarm'):badge('已确认','neutral')}</div>`:''}<div class="drawer-actions">${currentIncident()?'<button class="button" data-incident-resume>返回异常处置</button>':''}${!production&&d.type==='sensor'?`<button class="button" data-review-route="alarms" data-review-device="${esc(d.id)}">告警规则</button>`:''}${!production&&['air','fan','pump','light'].includes(d.type)?`<button class="button" data-review-route="equipment" data-review-device="${esc(d.id)}">策略设置</button>`:''}${!production&&d.type==='door'?`<button class="button" data-review-route="accessGrants" data-review-device="${esc(d.id)}">通行管理</button>`:''}${button('在位置图中查看','locate-detail','pin')}${button('查看告警中心','alarms-detail','alarm')}</div><p class="small muted" style="margin-top:25px">所有数值、绑定与记录为演示；此原型不连接现场。</p></div></section>`);}
let returnFocus=null;
function openOverlay(html){if(controlConfirmation&&incidentContext)incidentContext.returnTo=false;controlConfirmation=null;returnFocus=activeElement();writeHTML($('#overlay'),`<div class="overlay-backdrop" data-action="close"></div>${html}`);root.style.overflow='hidden';requestAnimationFrame(()=>$('#overlay').querySelector('button,input,select')?.focus());}
function closeOverlay(force=false){if(controlConfirmation&&incidentContext)incidentContext.returnTo=false;controlConfirmation=null;if(!force&&placement?.isOpen){placement?.close();return;}const wasAppearance=state.appearanceOpen;state.appearanceOpen=false;state.drawer=null;controlIntent=null;sceneReference=null;writeHTML($('#overlay'),'');root.style.overflow='';if(wasAppearance)root.querySelector('.appearance-trigger')?.focus();else if(returnFocus?.isConnected)returnFocus.focus();returnFocus=null;if(production)connectRendered();}
function modal(title,body,footer=''){openOverlay(`<section class="modal" role="dialog" aria-modal="true" aria-labelledby="modal-title"><div class="modal-header"><h2 id="modal-title">${title}</h2><button class="close" data-action="close" aria-label="关闭弹窗">${icon('close')}</button></div><div class="modal-body">${body}</div>${footer?`<div class="modal-footer">${footer}</div>`:''}</section>`);}
function openConfig(){if(production){options.onOpenEngineering?.();return;}reviewWorkbench?.open('alarms');}
function openProjectDisplaySettings(){if(production){options.onOpenEngineering?.();return;}modal('原型工程设置',`<p class="muted small" style="margin-bottom:20px">${esc(site().name)} · 配置设备归属与展示模块，页面结构由产品统一提供。</p><div class="config-title">当前工程包含的模块</div><div class="config-rows">${SITES[state.site].modules.map(m=>`<label class="config-row">${icon(MODULES[m].icon)}<span><strong>${MODULES[m].label}</strong><small>${MODULES[m].desc}</small></span><input class="switch" type="checkbox" name="module" value="${m}" ${state.modules[state.site].includes(m)?'checked':''}></label>`).join('')}</div><p class="config-note">模块取消后，其入口与原型设备目录一起移除。断线和无数据设备仍然保留，显示未知。</p><div class="section-label">工程默认外观</div><label class="field">默认主题<select id="project-theme">${Object.entries(APPEARANCE_PRESETS).map(([id,p])=>`<option value="${id}" ${state.projectThemes[state.site]===id?'selected':''}>${p.label}</option>`).join('')}</select></label><p class="config-note">选择“跟随工程默认”的浏览器会使用此主题；演示工程配置仅保存在当前浏览器。</p><div class="section-label">工程配置的内容</div><div class="config-rows"><div class="config-row">${icon('building')}<span><strong>站点、楼层、区域与设备</strong><small>选择设备类别，绑定相应状态或量测点。</small></span></div><div class="config-row">${icon('pin')}<span><strong>现场底图与设备位置</strong><small>在子模块“位置视图”里调整标记位置，无需重画页面。</small></span></div></div><p class="config-note">设置仅保存为本浏览器的评审副本，不构成现场发布。</p>`,`${button('恢复默认','reset','refresh')}${button('取消','close')}${button('应用到原型','save-config','check','primary')}`);}
function openScenarios(){if(production){openRuntimeTools();return;}modal('切换演示场景',`<div class="config-title">验证不同数据状态下的页面表现</div><label class="field">采集连接<select id="scenario-connection"><option value="online" ${!state.offline?'selected':''}>连接正常 · 按设备快照显示</option><option value="offline" ${state.offline?'selected':''}>连接中断 · 保留末次读数，状态未知</option></select></label><label class="field">UPS 工作模式<select id="scenario-ups"><option value="mains" ${state.powerMode==='mains'?'selected':''}>市电供电</option><option value="battery" ${state.powerMode==='battery'?'selected':''}>电池供电</option><option value="unknown" ${state.powerMode==='unknown'?'selected':''}>模式信号未知</option></select></label><label class="field">控制执行结果<select id="scenario-control-outcome" aria-label="控制执行结果"><option value="success" ${state.controlOutcome==='success'?'selected':''}>全部成功</option><option value="partial" ${state.controlOutcome==='partial'?'selected':''}>部分失败 / 未响应</option></select></label><label class="field">设备规模<select id="scenario-density" aria-label="演示设备规模"><option value="standard" ${state.controlDensity==='standard'?'selected':''}>${state.site==='north'?'当前样例 · 7 回路照明 / 4 台空调':'南溪站当前样例'}</option><option value="dense" ${state.controlDensity==='dense'?'selected':''}>北山站规模评审 · 30 回路照明 / 12 台空调</option></select></label><div class="notice">${icon('info')}演示场景只影响本页显示，不产生设备命令。</div><div class="section-label">建议评审路径</div><p class="small muted" style="line-height:2">1. 首页烟雾告警 → 消防位置图 → 设备详情。<br>2. 环境高温设备 → 趋势 → 切换连接中断。<br>3. UPS 市电 / 电池 / 未知 → 观察供电路径。<br>4. 切换南溪站 → 查看只有环境监测和给排水的工程。</p>`,`${button('取消','close')}${button('应用演示场景','save-scenario','check','primary')}`);}
function locateDevice(id,open=true){const d=deviceById(id);if(!d)return;const topology=production&&topologyEnabled(state.view)&&allFiltered().some(device=>device.id===id)?state.topology:undefined;if(!production&&d.placed===false)notify('该设备尚未放置，已打开所属楼层与设备信息。');setView(d.module,id,{topology});state.mode='map';state.floor=d.floor;state.selected=id;render();if(open)openDevice(id);}
listen(root,'click',event=>{const el=event.target.closest('[data-appearance-view],[data-appearance-preset],[data-appearance-nav],[data-appearance-card],[data-action],[data-view],[data-device],[data-locate],[data-mode],[data-floor],[data-trend],[data-overview-layout],[data-overview-scope],[data-select-device]');if(!el)return;if(el.dataset.appearanceView){setDefaultModuleMode(el.dataset.appearanceView);return;}if(el.dataset.appearancePreset){setAppearancePreset(el.dataset.appearancePreset);return;}if(el.dataset.appearanceNav){setAppearanceVariant('navStyle',el.dataset.appearanceNav);return;}if(el.dataset.appearanceCard){setAppearanceVariant('cardStyle',el.dataset.appearanceCard);return;}if(el.dataset.overviewLayout){
 homePreference=el.dataset.overviewLayout;
 if(spatialView==='overview'){state.overviewScope='station';state.selected=null;locationReference=null;locationPoints=[];}
 spatialView='';state.homeDiagram=null;stationWorkspace.regionKey=null;if(state.overviewLayout!==el.dataset.overviewLayout){state.selected=null;locationReference=null;}state.overviewLayout=el.dataset.overviewLayout;saveReview();render();return;}if(el.dataset.overviewScope){if(!el.disabled)selectOverviewScope(el.dataset.overviewScope,el.closest('.station-drawing-picker'));return;}if(el.dataset.selectDevice){if(el.classList.contains('aux-live-row')){toggleLiveRow(el);return;}const id=el.dataset.selectDevice,selected=el.getAttribute('aria-pressed')==='true';if(selected&&el.closest('.aux-overview-device-sidebar')&&dismissOverviewLocation())return;state.selected=production&&usesMapLayout()&&selected?null:id;locationFocus++;render();requestAnimationFrame(()=>root.querySelector(`[data-select-device="${id}"]`)?.focus({preventScroll:true}));return;}if(el.dataset.device){if(el.closest('.editable'))return;openDevice(el.dataset.device);return;}if(el.dataset.view){if(el.hasAttribute('data-health-pending')&&el.disabled)return;setView(el.dataset.view,undefined,{followModuleView:true});return;}if(el.dataset.locate){
 if(production&&!snapshot.preview&&el.closest('.aux-device-list'))locateListedDevice(el.dataset.locate);
 else locateDevice(el.dataset.locate);
 return;
}if(el.dataset.mode){
 if(production&&el.dataset.mode==='map'&&(state.mode!=='map'||spatialView)){
  const match=deviceDrawing(locationCatalog,state.site,state.selected,moduleScreenId);
  preferredScreenId=match?.screenId||'';
  locationReference=null;locationFocus++;
 }
 siteLookup?.abort();pendingLocation='';
 if(production&&el.dataset.mode==='cards'&&state.mode!=='cards'){
  listTarget=state.selected;locationFocus++;
 }
 spatialView='';locationModeExplicit=true;state.mode=el.dataset.mode;state.moduleModes[state.view]=state.mode;if(!production&&state.view!=='environment')state.region='all';saveReview();render();return;}if(el.dataset.floor){state.floor=Number(el.dataset.floor);state.selected=null;render();return;}if(el.dataset.trend){state.trendPeriod=el.dataset.trend;openDevice(state.drawer);return;}const a=el.dataset.action;if(production&&handleProductionAction(a,el))return;if(a==='close'){const dismissDevice=production&&el.classList.contains('overlay-backdrop')&&state.drawer&&usesMapLayout();closeOverlay();if(dismissDevice)selectLocationDevice(null);}else if(a==='home-menu')openHomeMenu();else if(a==='enter-presentation')void enterPresentation();else if(a==='exit-presentation')void exitPresentation();else if(a==='workspace-ops'){if(reviewWorkbench?.active)reviewWorkbench.close();else closeOverlay();}else if(a==='appearance')openAppearance();else if(a==='appearance-card-preview')previewModuleCards();else if(a==='appearance-default'){state.appearance=null;saveReview();applyAppearance();refreshAppearancePanel();$('#appearance-default')?.focus();}else if(a==='config')openConfig();else if(a==='scenarios')openScenarios();else if(a==='placement')openPlacement();else if(a==='fit'){state.selected=null;render();notify('已适应当前楼层画面。');}else if(a==='refresh'){if(production)options.onRefresh?.();else{render();notify('已重新载入当前演示快照。');}}else if(a==='save-config'){state.projectThemes[state.site]=$('#project-theme').value;state.modules[state.site]=[...root.querySelectorAll('input[name="module"]:checked')].map(i=>i.value);if(!state.modules[state.site].includes(state.overviewModule))state.overviewModule='all';saveReview();closeOverlay();if(!['overview','alarms'].includes(state.view)&&!state.modules[state.site].includes(state.view))setView('overview');else{const top=root.querySelector('main')?.scrollTop||0;render();root.querySelector('main')?.scrollTo({top,behavior:'instant'});}notify('工程显示配置已应用到原型，并保存为本浏览器副本。');}else if(a==='reset'){state.modules={north:[...SITES.north.modules],south:[...SITES.south.modules]};state.placements={};state.controlValues={};state.controlFeedback='';state.controlResults={};lightingTrials.clear();localOperations.clear();state.controlDensity='standard';incidentContext=null;equipmentControl.feedback={};equipmentControl.shortcuts={};state.controlOutcome='success';state.moduleModes={};state.defaultModuleMode='map';state.offline=false;state.powerMode='mains';state.overviewLayout='station';state.appearance=null;state.projectThemes={north:'light',south:'light'};for(const al of ALARMS)al.ack=['a4','a6','a7'].includes(al.id);saveReview();closeOverlay();setView('overview');notify('已恢复默认评审数据和布局。');}else if(a==='save-scenario'){state.offline=$('#scenario-connection').value==='offline';state.powerMode=$('#scenario-ups').value;state.controlOutcome=$('#scenario-control-outcome').value;const density=$('#scenario-density').value;if(density!==state.controlDensity){const trials=(lightingTrials.get(state.site)||[]).filter(scene=>scene.trial);state.controlDensity=density;lightingTrials.set(state.site,[...createLightingScenes(controlDevices('light')),...trials]);}closeOverlay();render();notify('演示场景已切换。');}else if(a==='locate-detail'){const id=state.drawer;closeOverlay();locateDevice(id,false);}else if(a==='alarms-detail')openSharedAlarms();});
listen(root,'change',e=>{const el=e.target,a=el.dataset.change;if(a==='site'){state.site=el.value;state.drawer=null;state.page=0;state.overviewModule='all';setView(state.view);}else if(a==='region'){state.region=el.value;state.page=0;render();}else if(a==='abnormal'){state.abnormal=el.checked;state.page=0;render();}else if(a==='power-mode'){state.powerMode=el.value;render();}else if(a==='overview-module'){state.overviewModule=el.value;state.selected=null;render();}});
listen(root,'keydown',e=>{if(e.key==='Escape'){if(incidentContext)incidentContext.returnTo=false;if(placement?.isOpen){placement?.close();return;}if($('#overlay').children.length){e.preventDefault();closeOverlay();return;}if(e.target.closest('.aux-overview-device-sidebar')&&dismissOverviewLocation()){e.preventDefault();return;}if(state.presentation||isNativeFullscreen()){e.preventDefault();void exitPresentation();}}if(e.key==='Tab'&&$('#overlay').children.length){const nodes=[...$('#overlay').querySelectorAll('button,input,select,a[href]')].filter(n=>!n.disabled);if(!nodes.length)return;const first=nodes[0],last=nodes.at(-1);if(e.shiftKey&&activeElement()===first){e.preventDefault();last.focus();}else if(!e.shiftKey&&activeElement()===last){e.preventDefault();first.focus();}}});
listen(window,'hashchange',()=>{const v=window.location.hash.slice(1);if(!production&&MODULES[v]&&v!==state.view)setView(v);});
placement=production?null:installPlacementWorkbench({root,state,MODULES,$,currentDevices,devicePointSlots,esc,icon,badge,site,statusBadge,openOverlay,closeOverlay,deviceCode,saveReview,render,notify,asset,listen});
// Only navigation hints live in memory. History gets an opaque key, never
// a telemetry value, permission, control intent or acknowledgement state.
const navigation=production&&!snapshot.preview?options.monitorNavigation:null;
const positionFields=['site','view','mode','page','search','region','abnormal','environmentType',
 'equipmentCategory','floor','selected','professional','topology','homeDiagram','overviewLayout',
 'overviewScope','overviewModule','homeSearch','homeExpanded','envOverviewFilter'];
let restoring=false;
function rememberMonitor(){
 if(!navigation||restoring||disposed)return;
 const route=window.history.state?.auxiliaryRuntimeView;
 if(route?.view!=='screen'||window.location.pathname!=='/ops')return;
 const previous=navigation.entries.get(route.position);
 const push=previous&&(previous.fields.view!==state.view||previous.fields.mode!==state.mode||
   (state.drawer&&previous.drawer!==state.drawer));
 const position=previous&&!push?route.position:window.crypto.getRandomValues(new Uint32Array(3)).join("-");
 const saved={project:snapshot.projectId,revision:snapshot.revisionId,spatialView,
   fields:Object.fromEntries(positionFields.map(key=>[key,state[key]])),
   screen:moduleScreenId||preferredScreenId,drawer:state.drawer,capacity:listCapacity};
 navigation.current=saved;
 navigation.entries.set(position,saved);
 if(navigation.entries.size>64)navigation.entries.delete(navigation.entries.keys().next().value);
 if(position!==route.position)window.history[push?'pushState':'replaceState'](
   {...window.history.state,auxiliaryRuntimeView:{...route,position}},'');
}
function restoreMonitor(saved){
 if(!saved||saved.project!==snapshot.projectId||saved.revision!==snapshot.revisionId||
    !Object.hasOwn(SITES,saved.fields.site)||!MODULES[saved.fields.view])return false;
 restoring=true;
 try{
  if($('#overlay').childElementCount)closeOverlay();
  Object.assign(state,saved.fields);
  spatialView=saved.spatialView===state.view&&(state.view==='overview'||spatialEnabled(state.view,state.modules[state.site]))?state.view:'';
  if(state.selected&&!deviceById(state.selected))state.selected=null;
  listCapacity=saved.capacity;
  preferredScreenId=moduleScreenId=saved.screen;locationModeExplicit=true;
  locationReference=null;locationPoints=[];locationFocus++;
  if(saved.drawer&&deviceById(saved.drawer))openProductionDevice(saved.drawer);
  else render();
 }finally{restoring=false;}
 rememberMonitor();return true;
}
if(production)applySnapshot(snapshot,false);
reviewWorkbench=production?null:createConfigurationWorkbench({root,window,listen,getContext:()=>({siteId:state.site,siteName:site().name,devices:currentDevices(),getQuality:currentQuality,moduleLabel:module=>MODULES[module]?.label||module,openDevice}),renderHost:render,closeOverlay,notify,modal,openDisplaySettings:openProjectDisplaySettings,openPosition:openPlacement,onTryLightingScene:scene=>{const scenes=lightingScenes();lightingTrials.set(state.site,[{...scene,trial:true},...scenes.filter(item=>item.id!==scene.id)]);state.view='overview';state.homeDiagram=null;},beforeOpen:()=>{if(state.presentation)void exitPresentation();},esc,icon});
loadReview();reviewWorkbench?.restoreHash(false);const initialView=production?'overview':window.location.hash.slice(1);if(MODULES[initialView]&&(initialView==='overview'||initialView==='alarms'||state.modules[state.site].includes(initialView))){state.view=initialView;state.mode=preferredModuleMode(initialView);}
if(navigation){
 navigation.restore=restoreMonitor;
 cleanup.push(()=>{if(navigation.restore===restoreMonitor)delete navigation.restore;});
}
if(!navigation||!restoreMonitor(navigation.current))render();
function overview(){
 const devices=currentDevices(),systems=homeSystems(devices,snapshot,state.modules[state.site]),birdseye=homeBirdseye(devices);
 const inventory=overviewInventory(devices,snapshot);
 const controlGroups=deviceControlGroups(devices,{includeAir:true,includeFan:true});
 const selectedArea=birdseye&&state.overviewScope==='station'&&stationWorkspace.site===state.site
  ?birdseye.areas.find(area=>stationWorkspace.regionKey==='birdseye:'+area.id):null;
 const locationSidebarHTML=overviewLocationSidebar();
 homeRealtimeView={birdseye:state.overviewScope==='station'?birdseye:null,selectedArea,showControls:!selectedArea&&!locationSidebarHTML};
 const diagramSystem=systems.find(system=>system.id===state.homeDiagram?.systemId);
 const diagramHTML=diagramSystem?renderHomeDiagram(state.homeDiagram,{
  systemLabel:diagramSystem.label,stationLabel:site().name,
  devices:diagramSystem.deferred?[]:sectionDevices(devices,diagramSystem.id,state.modules[state.site]),
  snapshot,deferred:diagramSystem.deferred,esc,
 }):'';
 return renderHomeOverview({systems,layout:state.overviewLayout,query:state.homeSearch,expandedId:state.homeExpanded,locationsBySystem:Object.fromEntries(homeSystemDefinitions.map(system=>[system.id,homeLocationChoices(locationCatalog,{stationId:state.site,equipmentIds:sectionDevices(devices,system.id,state.modules[state.site]).map(device=>device.id)})])),diagram:state.homeDiagram,diagramHTML,statusHTML:overviewStatusBar(devices,inventory),tabsHTML:overviewSwitch(),stationHTML:state.overviewLayout==='station'?stationOverview(birdseye,selectedArea):'',stationToolsHTML:homeStationTools(birdseye),stationAreaHTML:selectedArea?renderBirdseyeArea(selectedArea,stationWorkspace.birdseyeEquipmentId,birdseye.abnormalIds,{esc,deviceName:deviceDisplayName,icon,filter:stationWorkspace.birdseyeFilter}):'',locationSidebarHTML,alarmsHTML:homeAlarmSummary(birdseye,inventory.alarmsKnown),lightingHTML:homePanels.includes('light')?quickControlPanel():'',
  airHTML:homePanels.includes('air')?equipmentControlPanel(controlGroups.find(group=>group.type==='air')):'',
  fanHTML:homePanels.includes('fan')?equipmentControlPanel(controlGroups.find(group=>group.type==='fan')):'',controlStatusHTML:renderHomeControlStatus(),preview:snapshot.preview,esc,icon});
}
function renderHomeControlStatus(){
 const {message='',commandId='',busy}=homeControlStatus;
 const verify=commandId?`<button type="button" class="link-button" data-verify-home-control="${esc(commandId)}" ${busy?'disabled':''}>核查原命令</button>`:'';
 return `<span class="sr-only" role="status">${esc(message)}</span>${verify}`;
}
function homeBirdseye(devices=currentDevices()){
 if(!production||state.view!=='overview'||state.overviewLayout!=='station'||state.homeDiagram)return null;
 return stationBirdseyeModel(overviewLocations,devices,currentAlarms(),{
  allowProjectReferences:Object.keys(SITES).length===1,alarmReady:overviewAlarmsKnown(devices,snapshot)});
}
function homeAlarmSummary(birdseye,known){
 const alarms=snapshot.alarmReady&&!snapshot.preview?currentAlarms():[];
 const current=[],stale=[];
 for(const alarm of alarms){
  const status=alarm.record?.state;
  if(!status||status.synchronized&&!status.indeterminate)current.push(alarm);
  else if(status.occurrenceId)stale.push(alarm);
 }
 const summary=summarizeAuxiliaryAlarms(current);
 const records=[...new Map([...summary.pending,...summary.active,...summary.recovered].map(alarm=>[alarm.id,alarm])).values()].slice(0,20);
 const items=records.map(alarm=>alarmItem(alarm,{birdseye:!!birdseye?.alarmDestination(alarm.device)})).join('')
  +stale.slice(0,20-records.length).map(alarm=>alarmItem(alarm,{stale:true})).join('');
 const incomplete=known?'':`<p class="${items?'aux-home-alarm-note':'empty'}">${records.length?'部分告警状态待同步':'告警状态待同步'}</p>`;
 const content=incomplete+items||`<div class="empty aux-home-alarm-empty">${icon('alarm')}<p>当前无待处理告警</p></div>`;
 return `<section class="panel aux-home-alarms station-alarm-panel" aria-label="首页告警摘要"><div class="aux-home-panel-heading"><h2>${icon('alarm')}告警与恢复记录</h2><span>${known?summary.pending.length+' 条待确认':'待同步'}</span></div><div class="alarm-list">${content}</div>${snapshot.alarmMessage?`<div class="aux-home-alarm-note aux-monitor-notice"><span role="status">${esc(snapshot.alarmMessage)}</span>${snapshot.canRetryAlarms?'<button type="button" class="link-button aux-monitor-retry" data-action="refresh" aria-label="重试读取告警">重试</button>':''}</div>`:''}<div class="aux-home-alarm-footer"><button class="link-button" data-view="alarms">查看告警中心 ${icon('arrow')}</button></div></section>`;
}
function overviewStatusBar(devices,inventory){
 const initial=snapshot.initialAvailability;
 const available=initial?devices.filter(device=>initial.has(device.id)&&!snapshot.uncertainAlarmDeviceIds?.has(device.id)).length:inventory.current;
 const unknown=devices.length-available,alarmKnown=inventory.alarmsKnown;
 const abnormal=overviewAbnormalCount(devices);
 const pending=alarmKnown?summarizeAuxiliaryAlarms(currentAlarms()).pending.length:null;
 const syncing=snapshot.availabilityPending&&devices.length>0;
 const percent=syncing?'待同步':devices.length?(Math.floor(available/devices.length*1000)/10)+'%':'—';
 const availabilityTitle=syncing?'正在同步当前测点':`${available}/${devices.length}台设备采集数据有效；专用量测还需绑定对应设备角色`;
 const sourceTime=latestSourceTimeText(devices);
 return `<section class="panel v2-runtime-overview ${state.offline?'is-offline':''}" aria-labelledby="v2-overview-title"><div class="v2-overview-heading">${icon('signal')}<h2 id="v2-overview-title">运行概况</h2><span>${state.offline?'连接中断 · 待同步':snapshot.summaryMode?'全站摘要 · 关键点源时间 '+sourceTime:(production?'源时间 ':'演示源 ')+sourceTime}</span></div><div class="v2-overview-metrics"><div><span>设备总数</span><b>${devices.length}<small>台</small></b></div><div title="${availabilityTitle}"><span>采集数据可用率</span><b>${percent}</b></div><div class="is-warning"><span>异常设备</span><b>${alarmKnown?abnormal:'—'}<small>台</small></b></div><div class="is-unknown"><span>数据未知</span><b>${syncing?'—':unknown}<small>台</small></b></div><button data-view="alarms" data-health-pending ${alarmKnown?'':'disabled'} aria-label="待确认告警 ${pending===null?'待同步':pending+' 条'}"><span>待确认告警 ${icon('arrow')}</span><b>${pending??'—'}<small>条</small></b></button>${production?`<div><span>子模块</span><b>${auxiliarySections.length}<small>个</small></b></div>`:`<button class="v2-policy-metric" data-runtime-policy="all" aria-label="策略执行未接入，查看状态"><span>策略执行 ${icon('arrow')}</span><b>未接入</b></button>`}</div></section>`;
}
function stationRegionCatalog(){return buildStationRegions(currentDevices(),currentAlarms(),{statusOf:effectiveStatus,qualityOf:currentQuality,production});}
function currentStationRegion(catalog){
 if(state.view!=='overview'||state.overviewLayout!=='station'||stationWorkspace.site!==state.site||!stationWorkspace.regionKey)return null;
 return (catalog||stationRegionCatalog()).byKey.get(stationWorkspace.regionKey)||null;
}
function stationRegionAPI(){const catalog=stationRegionCatalog();return {siteId:state.site,canLocate:device=>device.placed!==false&&Number.isFinite(device.x)&&Number.isFinite(device.y)&&catalog.rooms.some(room=>room.floor===device.floor&&room.label===device.room&&room.position),esc,icon,getStatus:effectiveStatus,getQuality:currentQuality,reading:deviceReadingText,moduleLabel:module=>MODULES[module]?.label||module,canControl:device=>['air','pump','dehumidifier','heater','light','door'].includes(device.type)};}
function stationFloorLayer(devices,floor,catalog=stationRegionCatalog()){
 const located=devices.filter(device=>device.floor===floor&&device.placed!==false&&(state.overviewModule==='all'||device.module===state.overviewModule)&&catalog.rooms.some(room=>room.floor===device.floor&&room.label===device.room&&room.position));
 const visible=located.filter(device=>stationWorkspace.showAllDevices||state.selected===device.id||['danger','warning'].includes(effectiveStatus(device))||catalog.building.businessAlarms.some(alarm=>alarm.device===device.id));
 return {located,visible};
}
function stationFilterMarkup(devices,modules){
 if(!production&&(state.overviewScope==='station'||currentStationRegion()))return '';
 const layer=production?null:stationFloorLayer(devices,state.overviewScope==='floor2'?2:1);
 return `<div class="station-filter ${stationHasSelection()?'incident-filter-hidden':''}"><label for="station-module-filter" title="仅筛选楼层设备，区域风险始终汇总全部系统">${production?'设备图层':'设备类别'}</label><select id="station-module-filter" data-change="overview-module" class="filter-select" aria-label="选择站区设备类别"><option value="all">${production?'全部模块':'全部类别'}</option>${modules.map(module=>`<option value="${module}" ${state.overviewModule===module?'selected':''}>${MODULES[module].label}</option>`).join('')}</select>${layer?`<span class="station-filter-count" role="status" aria-live="polite" title="当前楼层、当前类别的已定位设备；勾选显示全部设备可查看正常设备">已显示 <b>${layer.visible.length}</b> / ${layer.located.length} 台</span>`:''}</div>`;
}
function stationCanvasMarkup(devices,birdseye,selectedArea){
 if(birdseye&&state.overviewScope==='station'&&spatialView==='overview')return spatialHost();
 if(birdseye&&state.overviewScope==='station')return renderStationBirdseye(birdseye,selectedArea?.id,{asset,esc,icon});
 const catalog=stationRegionCatalog(),region=currentStationRegion(catalog);
 if(region)return renderStationRegionWorkspace(region,catalog,stationWorkspace.tab,stationRegionAPI());
 const canvas=state.overviewScope==='station'?stationScene():plan(devices.filter(device=>device.floor===(state.overviewScope==='floor2'?2:1)&&(state.overviewModule==='all'||device.module===state.overviewModule)),state.overviewScope==='floor2'?2:1);
 if(production)return state.overviewScope==='station'?canvas+legend():canvas;
 return canvas+`<div class="map-legend station-area-legend"><span><i class="dot red"></i>严重告警</span><span><i class="dot amber"></i>一般告警</span><span><i class="dot gray"></i>数据未知</span>${stationWorkspace.showAllDevices&&state.overviewScope!=='station'?'<span><i class="dot"></i>正常</span>':''}${state.overviewScope==='station'?'<span class="station-area-legend-note">点区域查看详情</span>':`<label><input type="checkbox" data-station-show-all ${stationWorkspace.showAllDevices?'checked':''}>显示全部设备</label><button class="link-button" data-station-region="${state.overviewScope}">本层区域 ${icon('arrow')}</button>`}</div>`;
}
function openStationRegion(key){
 const region=stationRegionCatalog().byKey.get(key);if(!region)return;
 closeOverlay();stationWorkspace.regionKey=key;stationWorkspace.site=state.site;stationWorkspace.tab='summary';
 state.view='overview';state.homeDiagram=null;state.overviewLayout='station';state.overviewModule='all';state.selected=null;
 state.overviewScope=['room','floor'].includes(region.kind)&&[1,2].includes(region.floor)?`floor${region.floor}`:'station';
 if(!production)window.location.hash='overview';render();root.querySelector('.station-region-workspace')?.focus({preventScroll:true});
}
listen(root,'click',event=>{
 const area=event.target.closest('[data-station-region]');if(area){openStationRegion(area.dataset.stationRegion);return;}
 const back=event.target.closest('[data-station-region-back]');if(back){
  const region=currentStationRegion();stationWorkspace.regionKey=null;state.selected=null;
  if(!region||!['room','floor'].includes(region.kind)||![1,2].includes(region.floor))state.overviewScope='station';render();
  const target=region&&[...root.querySelectorAll('[data-station-region]')].find(button=>button.dataset.stationRegion===region.key);
  (target||root.querySelector(`[data-overview-scope="${state.overviewScope}"]`))?.focus({preventScroll:true});return;
 }
 const tab=event.target.closest('[data-station-region-tab]');if(tab&&['summary','devices','alarms'].includes(tab.dataset.stationRegionTab)&&currentStationRegion()){
  stationWorkspace.tab=tab.dataset.stationRegionTab;render();root.querySelector(`#station-region-tab-${stationWorkspace.tab}`)?.focus({preventScroll:true});return;
 }
 const locate=event.target.closest('[data-station-device-locate]');if(locate){
  const device=deviceById(locate.dataset.stationDeviceLocate);if(!device||!stationRegionAPI().canLocate(device))return;
  stationWorkspace.regionKey=null;state.overviewScope=device.floor===2?'floor2':'floor1';state.overviewModule='all';state.selected=device.id;render();
  root.querySelector(`[data-marker="${device.id}"]`)?.focus({preventScroll:true});
 }
});
listen(root,'change',event=>{if(!production&&event.target.matches('[data-station-show-all]')){stationWorkspace.showAllDevices=event.target.checked;render();root.querySelector('[data-station-show-all]')?.focus({preventScroll:true});}});
listen(root,'click',event=>{
 const expand=event.target.closest('[data-home-expand]');
 if(expand){const id=expand.dataset.homeExpand;if(!homeSystemDefinitions.some(system=>system.id===id))return;state.homeExpanded=expand.getAttribute('aria-expanded')==='true'?'':id;render();root.querySelector(`[data-home-expand="${id}"]`)?.focus({preventScroll:true});return;}
 const location=event.target.closest('[data-home-location]');
 if(location){
  const system=homeSystemDefinitions.find(system=>system.id===location.dataset.homeLocation);if(location.disabled||!system||system.deferred)return;
  const screenId=location.dataset.homeScreen||'',choices=homeLocationChoices(locationCatalog,{stationId:state.site,equipmentIds:sectionDevices(currentDevices(),system.id,state.modules[state.site]).map(device=>device.id)});
  if(screenId&&!choices.some(choice=>choice.screenId===screenId&&!choice.disabled))return;
  state.homeExpanded=system.id;
  setView(system.id,undefined,{mode:'map',screenId});return;
 }
 const child=event.target.closest('[data-home-diagram]');if(!child)return;
 const reference={systemId:child.dataset.homeSystem,kind:child.dataset.homeDiagram};if(!validHomeDiagram(reference))return;
 state.homeDiagram=reference;state.homeExpanded=reference.systemId;state.view='overview';state.drawer=null;state.selected=null;stationWorkspace.regionKey=null;locationPoints=[];locationFocus++;closeOverlay();render();
 root.querySelector(`[data-home-diagram="${reference.kind}"][data-home-system="${reference.systemId}"]`)?.focus({preventScroll:true});
});
listen(root,'input',event=>{if(!event.target.matches('[data-home-search]'))return;state.homeSearch=event.target.value;state.homeExpanded=null;render();});
listen(root,'click',event=>{if(event.target.closest('[data-home-clear]')){state.homeSearch='';render();root.querySelector('[data-home-search]')?.focus();}});
listen(root,'keydown',event=>{
 const tab=event.target.closest('.station-region-tabs [data-station-region-tab]');if(!tab||!['ArrowLeft','ArrowRight','Home','End'].includes(event.key))return;
 event.preventDefault();const keys=['summary','devices','alarms'],index=keys.indexOf(stationWorkspace.tab);
 stationWorkspace.tab=event.key==='Home'?keys[0]:event.key==='End'?keys.at(-1):keys[(index+(event.key==='ArrowRight'?1:-1)+keys.length)%keys.length];
 render();root.querySelector(`#station-region-tab-${stationWorkspace.tab}`)?.focus({preventScroll:true});
});

function stationScopeSwitch(){
 const locations=production?(overviewLocations.length?overviewLocations:[{id:'floor1',label:'工程底图'}]):stationRegionCatalog().floors.filter(floor=>[1,2].includes(floor.floor)).map(floor=>({id:floor.key,label:floor.label}));
 if(!production&&state.overviewScope!=='station'&&!locations.some(location=>location.id===state.overviewScope)){state.overviewScope='station';state.selected=null;}
 const selected=locations.find(item=>item.id===state.overviewScope)||locations.find(item=>!item.disabled)||locations[0],many=production&&locations.length>2;
 const tabs=[{id:'station',label:'站区鸟瞰'},...(many?[{...selected,label:'工程平面图'}]:locations)];
 const picker=many&&state.overviewScope!=='station'?`<details class="station-drawing-picker" data-dom-key="home-drawing-picker">
  <summary aria-label="选择工程平面图，当前 ${esc(selected.label)}"><span>${esc(selected.label)}</span></summary>
  <div class="station-drawing-options" role="group" aria-label="工程平面图">
   ${locations.map(item=>`<button type="button" data-overview-scope="${esc(item.id)}" aria-pressed="${item.id===state.overviewScope}" ${item.disabled?'disabled':''}>${esc(item.label)}</button>`).join('')}
  </div></details>`:'';
 return `<div class="station-scope-picker location-floor-tabs" role="group" aria-label="站区视图切换">${tabs.map((item,index)=>`${index===1?'<span class="location-floor-label" aria-hidden="true">楼层图</span>':''}<button type="button" data-overview-scope="${esc(item.id)}" aria-pressed="${state.overviewScope===item.id}" ${item.disabled?'disabled':''}>${esc(item.label)}</button>`).join('')}${picker}</div>`;
}
function selectOverviewScope(id,picker,equipmentId=null){
 const spatial=spatialView==='overview';
 if(!spatial)spatialView='';
 if(spatial&&id!=='station'&&!overviewLocations.some(item=>item.id===id&&!item.disabled))return;
 if(state.overviewScope!==id)locationPoints=[];
 if(picker)picker.open=false;
 if(state.overviewScope!==id)locationReference=null;
 state.overviewScope=id;
 stationWorkspace.regionKey=null;
 state.selected=equipmentId;
 if(equipmentId){state.overviewModule='all';locationFocus++;}
 render();
 const target=(picker?.isConnected?picker.querySelector('summary'):null)
  ||root.querySelector(`:is(.station-canvas-toolbar,.aux-home-station-tools) [data-overview-scope="${id}"]`)
  ||(id==='station'?root.querySelector(spatial?'[data-spatial-open="overview"]':'[data-overview-layout="station"]'):null);
 target?.focus({preventScroll:true});
}
listen(document,'pointerdown',event=>{
 const picker=root.querySelector('.station-drawing-picker[open]');
 if(picker&&!event.composedPath().includes(picker))picker.open=false;
});
listen(root,'focusout',event=>{
 const picker=event.target.closest('.station-drawing-picker[open]');
 if(picker&&event.relatedTarget&&!picker.contains(event.relatedTarget))picker.open=false;
});
listen(root,'keydown',event=>{
 const picker=event.target.closest('.station-drawing-picker');
 if(!picker)return;
 if(event.key==='Escape'&&picker.open){
  event.preventDefault();
  picker.open=false;
  picker.querySelector('summary')?.focus({preventScroll:true});
  return;
 }
 if(!['ArrowDown','ArrowUp','Home','End'].includes(event.key))return;
 if(!picker.open&&['Home','End'].includes(event.key))return;
 event.preventDefault();
 picker.open=true;
 const options=Array.from(picker.querySelectorAll('.station-drawing-options button:not(:disabled)'));
 const index=options.indexOf(event.target),last=options.length-1;
 const destinations={Home:0,End:last,ArrowDown:Math.min(index+1,last),ArrowUp:index<0?last:Math.max(0,index-1)};
 options[destinations[event.key]]?.focus();
});
function homeStationTools(birdseye){
 const spatial=spatialView==='overview';
 const floors=birdseye?renderBirdseyeTools(birdseye,esc,state.overviewScope,spatial):'';
 const back=(floors||spatial)&&state.overviewScope!=='station'
  ?`<button type="button" class="button birdseye-back" data-overview-scope="station">${spatial?'返回三维站区':'返回鸟瞰'}</button>`:'';
 if(spatial&&!floors)return back;
 return `<div class="aux-home-station-tools">${floors||`<div class="station-scopes">${stationScopeSwitch()}</div>`}${back}</div>`;
}
function stationOverview(birdseye,selectedArea){const ds=currentDevices(),modules=state.modules[state.site];return `<section class="panel station-central" aria-label="站区视图"><div class="station-view-body">${stationCanvasMarkup(ds,birdseye,selectedArea)}</div><div class="station-focus ${!production&&state.overviewScope!=='station'&&!currentStationRegion()?'station-floor-focus':''}">${stationSelectionMarkup()}${stationFilterMarkup(ds,modules)}<span class="station-strip-note ${stationHasSelection()?'incident-filter-hidden':''}">${production?(state.overviewScope==='station'?'概念站区示意 · 实际位置见工程底图':snapshot.preview?'工程草稿底图 · 位置待调整':'已发布工程底图 · 按原图显示'):state.overviewScope==='station'?'概念站区示意 · 演示数据':(stationWorkspace.showAllDevices?'显示全部已定位设备':'仅显示异常 / 选中设备')+' · 区域风险汇总全部系统'}</span>${production||state.overviewScope==='station'?`<span class="station-aggregation ${stationHasSelection()?'incident-filter-hidden':''}">${state.overviewScope==='station'?'站区图标按区域聚合':overviewLocations.find(item=>item.id===state.overviewScope)?.projectReference?'工程参考图 · 待定位':production?'按房间及设备类型聚合':'楼层图展示单个设备'}</span>`:``}</div></section>`;}

listen(root,'click',event=>{
 const target=event.target.closest('[data-birdseye-area],[data-birdseye-back],[data-birdseye-floor],[data-birdseye-alarm],[data-birdseye-filter]');
 if(!target)return;
 const birdseye=homeBirdseye();
 if(!birdseye)return;
 if(target.dataset.birdseyeFilter){
  const filter=target.dataset.birdseyeFilter;
  if(!['all','abnormal','unknown'].includes(filter)||filter===stationWorkspace.birdseyeFilter)return;
  stationWorkspace.birdseyeFilter=filter;
  render();
  const list=root.querySelector('.birdseye-area-members');
  if(list)list.scrollTop=0;
  return;
 }
 if(target.hasAttribute('data-birdseye-back')){
  const key=stationWorkspace.regionKey;
  stationWorkspace.regionKey=null;
  stationWorkspace.birdseyeEquipmentId='';
  stationWorkspace.birdseyeFilter='all';
  render();
  if(key?.startsWith('birdseye:'))root.querySelector(`button[data-birdseye-area="${key.slice(9)}"]`)?.focus({preventScroll:true});
  return;
 }
 if(target.dataset.birdseyeFloor){
  const floor=birdseye.floors.find(floor=>floor.label===target.dataset.birdseyeFloor);
  const picker=root.querySelector(`[data-birdseye-picker="${target.dataset.birdseyeFloor}"]`)||root.querySelector('[data-birdseye-picker="all"]');
  if(floor&&picker){
   picker.open=true;
   [...picker.querySelectorAll('button:not(:disabled)')].find(button=>floor.drawings.some(drawing=>drawing.id===button.dataset.overviewScope))?.focus({preventScroll:true});
  }
  return;
 }
 const alarm=currentAlarms().find(alarm=>alarm.id===target.dataset.birdseyeAlarm);
 if(alarm?.record&&options.onLocateAlarm){options.onLocateAlarm(alarm.record);return;}
 const destination=alarm&&birdseye.alarmDestination(alarm.device);
 if(destination?.scope){selectOverviewScope(destination.scope,null,alarm.device);return;}
 const area=destination?.area||target.dataset.birdseyeArea;
 if(!birdseye.areas.some(item=>item.id===area))return;
 state.overviewScope='station';
 state.selected=null;
 stationWorkspace.site=state.site;
 if(stationWorkspace.regionKey!=='birdseye:'+area||alarm)stationWorkspace.birdseyeFilter='all';
 stationWorkspace.regionKey='birdseye:'+area;
 stationWorkspace.birdseyeEquipmentId=alarm?.device||'';
 render();
 root.querySelector('[data-birdseye-back]')?.focus({preventScroll:true});
});

function monitoringContext(){return {statusOf:effectiveStatus,qualityOf:currentQuality,signalOf:deviceSignal,alarms:currentAlarms()};}
function monitoringSummaryPanel(){

 const devices=currentDevices('monitoring'),model=monitoringOverview(devices,monitoringContext());
 return `<section class="panel compact-panel v2-monitoring-panel" aria-labelledby="v2-monitoring-title"><div class="panel-head v2-panel-header"><h2 id="v2-monitoring-title">${icon('chart')} 在线监测</h2><button class="link-button" data-view="monitoring">详情 ${icon('arrow')}</button></div><div class="v2-monitor-summary" role="group" aria-label="在线监测状态汇总"><span><b>${model.total}</b>监测项</span><span><b class="${model.abnormal?'text-amber':''}">${model.unknown===model.total&&!model.abnormal?'—':model.abnormal}</b>业务异常</span><span class="is-unknown"><b>${model.unknown}</b>数据未知</span></div><div class="v2-monitor-grid">${renderMonitoringItems(model,{esc})}</div><div class="v2-measurement-footer"><span>${state.offline?'连接中断 · 当前量测待同步':(production?'源时间 ':'演示阈值 / 历史 · 源 ')+latestSourceTimeText(devices)}</span>${model.hidden?`<button class="link-button" data-view="monitoring">全部 ${model.total} 项 ${icon('arrow')}</button>`:''}</div></section>`;
}
function openMonitoringDevice(device){
 state.drawer=device.id;state.selected=device.id;render();
 const item=monitoringItem(device,monitoringContext());item.device={...device,pointSlots:devicePointSlots(device)};
 openOverlay(renderMonitoringDetail(item,{esc,icon}));
}
listen(root,'click',event=>{const button=event.target.closest('[data-monitoring-object]');if(!production&&button)openStationRegion(button.dataset.monitoringObject);});
function legacyMonitoringSummaryPanel(){
 const devices=currentDevices('monitoring'),rank={danger:0,warning:1,offline:2,normal:3};
 const rows=devices.slice().sort((a,b)=>rank[effectiveStatus(a)]-rank[effectiveStatus(b)]);
 const unknown=rows.filter(device=>effectiveStatus(device)==='offline').length;
 const abnormal=rows.filter(device=>['warning','danger'].includes(effectiveStatus(device))).length;
 const category=device=>({sf6:'SF₆',pd1:'局部放电',oil1:'主变油温',ups1:'UPS 电源'}[device.id]||'在线量测');
 return `<section class="panel compact-panel v2-monitoring-panel" aria-labelledby="v2-monitoring-title"><div class="panel-head v2-panel-header"><h2 id="v2-monitoring-title">${icon('chart')} 在线监测</h2><button class="link-button" data-view="monitoring">详情 ${icon('arrow')}</button></div><div class="v2-monitor-summary"><span>${devices.length} 台设备</span><span>业务异常 <b class="${abnormal?'text-amber':''}">${devices.length===unknown?'—':abnormal}</b></span><span>未知 <b>${unknown}</b></span></div><div class="v2-monitor-grid">${rows.map(device=>{
  const status=effectiveStatus(device),unknown=status==='offline',insight=measurementInsight(device,'value',state.offline);
  const hint=unknown?'数据待同步':device.type==='ups'?(deviceSignal(device)==='电池供电'?'电池供电 · 关注续航':'在线双变换'):insight.upper===null?'未配置阈值':`上限 ${insight.upper}${device.unit||''}`;
  return `<button class="v2-monitor-item ${status}" data-device="${esc(device.id)}" aria-label="${esc(deviceDisplayName(device))}，${unknown?'数据未知':esc(deviceSignal(device))+(device.unit||'')}，${esc(hint)}" title="${esc(deviceDisplayName(device))} · ${esc(device.room)} · ${esc(device.type==='ups'?hint:insight.label)}"><span class="v2-monitor-label">${category(device)}</span><strong class="v2-monitor-reading">${unknown?'未知':device.type==='ups'?(deviceSignal(device)==='电池供电'?'电池':'在线'):esc(deviceSignal(device))}${!unknown&&device.unit?`<small>${esc(device.unit)}</small>`:''}</strong><span class="v2-monitor-context">${esc(hint)}${insight.available&&insight.trend?`<small>${esc(insight.trend)}</small>`:''}</span>${insight.available&&insight.ratio!==null?`<progress class="v2-threshold-bar" value="${insight.ratio}" max="100" aria-label="${category(device)}为上限的${Math.round(insight.ratio)}%"></progress>`:''}</button>`;
 }).join('')||'<div class="empty">尚未配置在线监测设备</div>'}</div><div class="v2-measurement-footer">${state.offline?'连接中断 · 量测待同步':(production?'源时间 ':'演示阈值 / 历史 · 源 ')+latestSourceTimeText(devices)}</div></section>`;
}

function environmentSummaryPanel(){
 const model=summarizeEnvironment(currentDevices('environment'),effectiveStatus);
 return renderEnvironmentSummary(model,state.envOverviewFilter,{esc,icon});
}
function openEnvironmentRegion(key){
 if(production){const region=summarizeEnvironment(currentDevices('environment'),effectiveStatus).regions.find(item=>item.key===key);if(region)setView('environment',undefined,{region:region.room,mode:'cards'});return;}
 const region=summarizeEnvironment(currentDevices('environment'),effectiveStatus).regions.find(region=>region.key===key);if(!region)return;
 const devices=[...region.devices].sort((a,b)=>({danger:0,warning:1,offline:2,normal:3}[a.summaryStatus]-{danger:0,warning:1,offline:2,normal:3}[b.summaryStatus]));
 const controlDevice=deviceControlGroups(currentDevices().filter(device=>device.floor===region.floor&&device.room===region.room)).flatMap(group=>group.devices)[0];
 const firstAlarm=rankIncidentAlarms(currentAlarms().filter(alarm=>(alarm.state==='active'||!alarm.ack)&&region.devices.some(device=>device.id===alarm.device)))[0];
 const reading=device=>device.summaryStatus==='offline'?'—':device.type==='sensor'?`${device.temperature}℃ / ${device.humidity}%`:device.value;
 modal(`${esc(region.room)} · 环境设备`,
  `<div class="v2-env-detail-summary"><span>${region.floor}F · ${region.devices.length} 台设备</span><span class="text-amber">异常 ${region.abnormal.length}</span><span>数据未知 ${region.unknown.length}</span></div><p class="v2-env-detail-note">最高温与湿度范围仅统计有效设备，异常及未知设备优先展示。</p><div class="table-wrap"><table aria-label="${esc(region.room)}环境设备"><thead><tr><th>设备</th><th>当前量测 / 状态</th><th>业务状态</th><th>数据质量</th><th>操作</th></tr></thead><tbody>${devices.map(device=>`<tr><td><strong>${esc(deviceDisplayName(device))}</strong><small>${esc(device.issue||device.id.toUpperCase())}</small></td><td>${esc(reading(device))}</td><td>${statusBadge(device)}</td><td>${qualityBadge(device)}</td><td><button class="link-button" ${device.summaryStatus!=='normal'?'data-incident-device':'data-device'}="${esc(device.id)}">${device.summaryStatus!=='normal'?'判断与处理':'详情'}</button></td></tr>`).join('')}</tbody></table></div>`,
  `<button class="button" data-action="close">关闭</button>${controlDevice?`<button class="button" data-region-control="${esc(controlDevice.id)}">控制该区域设备</button>`:''}${firstAlarm?`<button class="button primary" data-incident="${esc(firstAlarm.id)}">处理首要异常</button>`:''}<button class="button" data-env-open="${esc(region.room)}">查看该区域设备 ${icon('arrow')}</button>`);
}
listen(root,'click',event=>{
 const button=event.target.closest('[data-env-filter],[data-env-region],[data-env-open]');if(!button)return;
 if(button.dataset.envFilter){const filter=button.dataset.envFilter;state.envOverviewFilter=state.envOverviewFilter===filter?'all':filter;render();root.querySelector(`[data-env-filter="${filter}"]`)?.focus({preventScroll:true});}
 else if(button.dataset.envRegion){openEnvironmentRegion(button.dataset.envRegion);}
 else setView('environment',undefined,{region:button.dataset.envOpen==='all'?'all':button.dataset.envOpen,mode:'cards'});
});

// V2 review interactions stay in this page's memory; they never dispatch commands.
function controlDevices(type){return currentDevices().filter(d=>d.type===type);}
function controlUnknown(d){return effectiveStatus(d)==='offline';}
function controlOn(d){return ['开启','开启超时','运行'].includes(d.value);}
function controlBlocked(device){return !!device&&localOperations.list({siteId:state.site,deviceId:device.id}).some(record=>record.entries.some(entry=>entry.outcome==='unanswered'));}
function controlRow(device,expected,disposition='execute',reason=''){return {device,expected,disposition,reason,known:currentQuality(device).valid&&effectiveStatus(device)!=='offline'};}
function pendingDeviceButton(id,inline=false){return `<button class="v2-control-button is-locked ${inline?'v2-region-state':''}" data-pending-device="${esc(id)}" title="上次操作结果未知，同设备操作已锁定">核查上次操作</button>`;}
function checkControlPlan(plan){
 if(!plan)return false;
 const blocked=(plan.lockTargets||plan.rows.filter(row=>row.disposition==='execute').map(row=>row.device)).filter(controlBlocked);
 if(blocked.length){openPendingOperations(blocked.map(device=>device.id));notify('上次操作结果未知，本次操作未执行；请先核查原操作。');return false;}
 if(!plan.rows.some(row=>row.disposition==='execute')){notify('当前没有可执行的设备，未发送动作。');return false;}
 return canRecordOperation();
}
function controlFingerprint(plan){return controlPlanFingerprint(plan,{siteId:state.site,outcome:state.controlOutcome,offline:state.offline,density:state.controlDensity});}
function requestControl(build,{confirm=true}={}){
 if(production)return;
 const plan=build();if(!checkControlPlan(plan))return;
 if(!confirm){plan.execute();return;}
 const fingerprint=controlFingerprint(plan),siteId=state.site;
 openOverlay(renderControlConfirmation(plan,{siteName:site().name,esc,icon}));
 controlConfirmation={build,fingerprint,siteId};
}
listen(root,'click',event=>{
 const button=event.target.closest('[data-control-confirm]');if(!button||production||!controlConfirmation)return;
 const pending=controlConfirmation;controlConfirmation=null;button.disabled=true;
 if(pending.siteId!==state.site){closeOverlay();notify('站点已变化，请重新选择操作。');return;}
 const plan=pending.build();
 if(!plan||pending.fingerprint!==controlFingerprint(plan)){closeOverlay();notify('设备状态或操作范围已变化，请重新核对后操作。');return;}
 closeOverlay();
 if(checkControlPlan(plan))plan.execute();
});
function controlButton(label,type,value,id,inline=false){
 if(production){const device=id&&deviceById(id),action=auxiliaryControlAction(type,value?'on':'off');return `<button class="v2-control-button ${inline?'v2-region-state v2-light-toggle':''} ${value?'is-on':'is-off'}" ${device?`data-device-control="${esc(device.id)}" data-control-action="${esc(action)}" data-control-label="${esc(label)}"`:''} title="${device?(inline?'提交已发布的对应开关动作':'核对已发布的对应动作后提交'):'请使用已发布的照明场景'}" ${!device||!action||device.status!=='normal'||snapshot.preview||!options.linkageRuntime||inline&&homeControlStatus.busy?'disabled':''}>${esc(label)}</button>`;}

 const all=(id?controlDevices(type).filter(d=>d.id===id):controlDevices(type)).filter(device=>id||type!=='light'||value||!device.dutyLighting);
 if(id&&all.some(controlBlocked))return pendingDeviceButton(id,inline);
 const devices=type==='door'?all:summarizeQuickControl(all,effectiveStatus).eligible;
 const disabled=!devices.length||devices.some(controlUnknown)||devices.every(d=>controlOn(d)===value);
 return `<button class="v2-control-button ${inline?'v2-region-state v2-light-toggle':''} ${value?'is-on':'is-off'}" data-demo-control="${type}" data-demo-value="${value?'on':'off'}" ${inline?'data-demo-inline':''} ${id?`data-demo-device="${esc(id)}" aria-label="${esc(all[0]?deviceDisplayName(all[0]):id)}${esc(label)}"`:''} ${disabled?'disabled':''}>${esc(label)}</button>`;
}
function accessControlPanel(){
 if(!state.modules[state.site].includes('security'))return '';
 const devices=currentDevices('security'),doors=devices.filter(device=>device.type==='door'),infrared=devices.filter(device=>device.type==='infrared');
 const unknown=devices.filter(controlUnknown).length;
 const alarmKnown=production?snapshot.alarmReady&&!snapshot.alarmUncertain:!state.offline,alarms=currentAlarms().filter(alarm=>alarm.state==='active'&&devices.some(device=>device.id===alarm.device)).length;
 const intrusion=infrared.filter(device=>!controlUnknown(device)&&device.value==='触发').length;
 const recent=localOperations.list({siteId:state.site,scope:'security'})[0];
 return `<section class="panel compact-panel v2-access-panel v2-security-panel" aria-labelledby="v2-access-title"><div class="panel-head v2-panel-header"><h2 id="v2-access-title">${icon('security')} 安防系统</h2><div class="v2-header-meta">${recent?`<button class="link-button v2-security-last" data-operation-history="security">已模拟${esc(recent.action)} ${icon('arrow')}</button>`:`<span>${devices.length} 台设备</span>`}<button class="link-button" data-view="security">详情 ${icon('arrow')}</button>${!production?renderControlMenu({label:'安防系统',scope:'security',section:'security',esc,icon}):''}</div></div><div class="v2-security-summary"><span><b class="${alarms?'text-amber':''}">${alarmKnown?alarms:'—'}</b> 活动告警</span><span><b>${production&&infrared.some(controlUnknown)||state.offline?'—':intrusion}</b> 入侵触发</span><span><b>${unknown}</b> 数据未知</span></div><div class="v2-door-list">${doors.map(device=>{
  const unknown=controlUnknown(device),on=controlOn(device),timeout=device.value==='开启超时'&&!unknown;
  return `<article class="v2-door-row" data-door-row="${esc(device.id)}" tabindex="-1"><span class="v2-door-icon ${unknown?'is-unknown':on?'is-open':''}">${icon('door')}</span><div class="v2-door-copy"><strong>${esc(deviceDisplayName(device))}</strong><small>${device.floor??'—'}F · ${esc(device.room)} <span class="v2-door-status ${timeout?'text-amber':''}">${unknown?'状态未知':timeout?'开启超时':on?'已开门':'已关门'}</span></small></div><div class="v2-door-actions">${controlBlocked(device)?pendingDeviceButton(device.id):controlButton('开门','door',true,device.id)+controlButton('关门','door',false,device.id)}</div></article>`;
 }).join('')||'<div class="empty">当前工程未配置门禁设备</div>'}</div><div class="v2-infrared-grid" aria-label="红外探测设备">${infrared.map(device=>`<button data-device="${esc(device.id)}" class="v2-infrared-item ${controlUnknown(device)?'offline':device.value==='触发'?'danger':'normal'}"><span>${icon('security')}${esc(deviceDisplayName(device))}</span><strong>${controlUnknown(device)?'数据未知':esc(device.value)}</strong></button>`).join('')||'<span class="muted">未配置红外探测设备</span>'}</div></section>`;
}
function controlRegionLabel(region,group){
 if(region.devices.length===1)return {on:group.on,off:group.off,abnormal:'异常',unknown:'数据未知'}[controlState(region.devices[0],effectiveStatus)];
 return [[region.abnormal,'异常'],[region.unknown,'未知'],[region.on,group.on],[region.off,group.off]].filter(([count])=>count).map(([count,label])=>`${count}${label}`).join(' · ');
}
function quickControlPanel(){
 const shortcutLimit=3;
 return QUICK_CONTROL_GROUPS.filter(group=>group.type==='light'&&(production||controlDevices(group.type).length)).map(group=>{
  const devices=controlDevices(group.type),unconfigured=production?currentDevices().filter(device=>device.module==='lighting'&&device.type!=='light'):[],model=summarizeQuickControl(devices,effectiveStatus),result=state.controlResults[state.site+':'+group.type];
  return `<section class="panel v2-control-panel" data-station-control="light" data-control-group="${group.type}" aria-labelledby="v2-control-${group.type}"><div class="panel-head v2-panel-header"><h2 id="v2-control-${group.type}">${icon(group.icon)} ${group.title}</h2><div class="v2-header-meta"><button class="link-button v2-control-all" data-control-list="${group.type}" aria-label="查看全部${group.title.slice(2)}设备">全部设备 ${icon('arrow')}</button>${production?'':renderControlMenu({label:group.title,scope:group.type,section:'lightingScenes',esc,icon})}</div></div><div class="v2-control-content"><div class="v2-control-stats" aria-label="${group.title}状态汇总">${[['on',group.on],['off',group.off],['abnormal','异常'],['unknown','未知']].map(([key,label])=>`<span class="is-${key}"><b>${key==='unknown'?model.counts.unknown+unconfigured.length:!devices.length?'—':model.counts[key]}</b>${label}</span>`).join('')}</div><div class="v2-control-regions" aria-label="${group.title}常用回路">${stableControlShortlist(devices,'light',lightingSelection(),shortcutLimit).map(device=>{
   const region=summarizeQuickControl([device],effectiveStatus).regions[0];
   const tone=region.abnormal?'abnormal':region.unknown?'unknown':region.on?'on':'off';
   const circuitState=controlState(device,effectiveStatus),turnOn=circuitState==='off';
   const action=circuitState==='on'?'关闭':turnOn?'开启':circuitState==='unknown'?'待同步':'不可控';
   const observed={on:'已开',off:'已关',unknown:'未知',abnormal:'异常'}[circuitState];
   return `<article class="v2-control-region is-${tone} ${device.id===lightingSelection()?'is-selected':''}" data-lighting-card="${esc(device.id)}"><button class="v2-lighting-device" data-lighting-shortcut="${esc(device.id)}" title="${esc(device.name)}" aria-label="查看${esc(device.name)}控制详情"><span class="v2-region-icon">${icon(group.icon)}</span><span class="v2-region-copy"><span class="v2-region-name">${esc(device.name.replace(/照明回路$/,'').trim())}</span><small title="${device.dutyLighting?'值守':(device.floor===null?'位置待配置':device.floor+'F')}">${observed}</small></span></button>${controlButton(action,group.type,turnOn,device.id,true)}</article>`;
  }).join('')}${unconfigured.slice(0,Math.max(0,shortcutLimit-devices.length)).map(device=>`<article class="v2-control-region is-unknown" data-unconfigured-light="${esc(device.id)}"><button class="v2-lighting-device" data-device="${esc(device.id)}" title="${esc(deviceDisplayName(device))}"><span class="v2-region-icon">${icon('lighting')}</span><span class="v2-region-copy"><span class="v2-region-name">${esc(deviceDisplayName(device))}</span><small title="开关角色待绑定">待绑定</small></span></button>${options.onOpenEngineering?`<button class="v2-control-button" data-configure-control="light" data-equipment-id="${esc(device.id)}">配置</button>`:'<button class="v2-control-button" disabled>待绑定</button>'}</article>`).join('')}${!devices.length&&!unconfigured.length?`<div class="v2-station-control-empty"><strong>照明回路待配置</strong><p>绑定照明设备及开关反馈后，这里显示各回路状态。</p>${options.onOpenEngineering?'<button class="button" data-configure-control="light">配置照明设备</button>':'<span class="small muted">请由有设备建模权限的人员完成配置。</span>'}</div>`:''}</div>${production?`<div data-aux-lighting-root data-dom-key="lighting-scenes:${esc(state.site)}"></div>`:lightingSceneButtons()}${production?'':`<div class="v2-control-result"><div class="v2-lighting-aux" aria-label="辅助批量照明操作">${controlButton('全部开灯',group.type,true)}${controlButton(devices.some(device=>device.dutyLighting)?'关闭非值守灯':'全部关灯',group.type,false)}</div><span role="status" aria-live="polite">${result?`<button class="link-button ${result.failed||result.unanswered||result.skipped?'text-amber':''}" data-control-result="light" title="${esc(result.action)}" aria-label="查看全站灯光最近模拟执行结果">${result.sceneId?esc(result.action.replace(/^场景 · /,''))+' · ':''}${esc(lightingResultText(result))}${icon('arrow')}</button>`:'<span class="v2-last-operation-empty">暂无本页操作</span>'}</span></div>`}</div></section>`;
 }).join('');
}

function lightingScenes(){
 if(production)return [];
 if(!lightingTrials.has(state.site))lightingTrials.set(state.site,createLightingScenes(controlDevices('light')));
 return lightingTrials.get(state.site);
}
function lightingResultText(result){
 return [[result.succeeded,'成功'],[result.failed,'失败'],[result.unanswered,'未响应'],[result.kept,'保持'],[result.skipped,'未执行']].filter(([count],index)=>count||index===0).map(([count,label])=>`${label} ${count}`).join(' · ');
}
function lightingSceneButtons(){
 return `<div class="v2-light-scene-row" role="group" aria-label="常用照明场景"><span>场景</span>${lightingScenes().filter(scene=>scene.favorite).slice(0,2).map(scene=>`<button class="v2-light-scene-button" data-light-scene="${esc(scene.id)}" title="${esc(scene.trial?'草稿试用':scene.description)} · ${esc(lightingSceneSummary(scene))}">${icon('layers')}<span class="v2-scene-button-name">${esc(scene.name)}</span>${scene.trial?'<small>试用</small>':''}</button>`).join('')}<button class="link-button v2-more-scenes" data-light-scene-list>更多场景 ${icon('arrow')}</button></div>`;
}
function openLightingScenes(){
 openControlContext('照明场景',`<p class="v2-context-note">选择场景可模拟执行已指定的回路动作；未指定回路保持现状。</p><div class="v2-light-scene-choices">${lightingScenes().map(scene=>`<div><span class="v2-light-scene-choice-icon">${icon('lighting')}</span><div><strong>${esc(scene.name)}<small>${scene.trial?'草稿试用':'示例场景'}</small></strong><p>${esc(scene.description||lightingSceneSummary(scene))}</p><small>${esc(lightingSceneSummary(scene))}</small></div><button class="button" data-light-scene="${esc(scene.id)}">模拟执行</button></div>`).join('')}</div><button class="button primary v2-create-scene" data-review-route="lightingScenes">${icon('plus')}自定义场景</button>`);
}
function runLightingScene(id){requestControl(()=>lightingControlPlan(id));}
function lightingControlPlan(id){
 const scene=lightingScenes().find(scene=>scene.id===id);if(!scene)return null;
 const plan=planLightingScene(scene,controlDevices('light'),effectiveStatus);
 if(plan.errors.length){notify(plan.errors.join(' '));return null;}
 const action='场景 · '+scene.name,detail=`${scene.trial?'草稿试用快照':'示例场景'} · ${lightingSceneSummary(scene)}`;
 return {action,detail,lockTargets:[...plan.commands.map(item=>item.device),...plan.unavailable],rows:[
  ...plan.commands.map(({device,action})=>controlRow(device,action==='on'?'开启':'关闭')),
  ...plan.kept.map(device=>controlRow(device,'保持现状','keep','场景未指定动作或明确保持')),
  ...plan.unavailable.map(device=>controlRow(device,'不执行','skip','数据无效或设备异常'))
 ],execute(){
  const entries=plan.commands.map(({device,action},index)=>{
   const outcome=state.controlOutcome==='partial'?(index===plan.commands.length-1?'unanswered':index===plan.commands.length-2?'failed':'success'):'success';
   if(outcome==='success')state.controlValues[state.site+':'+device.id]={...state.controlValues[state.site+':'+device.id],value:action==='on'?'开启':'关闭'};
   return {id:device.id,name:device.name,outcome,before:device.value,expected:action==='on'?'开启':'关闭',observed:deviceById(device.id).value};
  });
  for(const device of plan.kept)entries.push({id:device.id,name:device.name,outcome:'kept'});
  for(const device of plan.unavailable)entries.push({id:device.id,name:device.name,outcome:'skipped'});
  const result={sceneId:scene.id,action,time:new Date().toLocaleTimeString('zh-CN',{hour12:false,timeZone:'Asia/Shanghai'}),entries,succeeded:entries.filter(entry=>entry.outcome==='success').length,failed:entries.filter(entry=>entry.outcome==='failed').length,unanswered:entries.filter(entry=>entry.outcome==='unanswered').length,kept:plan.kept.length,skipped:plan.unavailable.length};
  state.controlResults[state.site+':light']=result;
  recordLocalOperation(action,entries,detail);
  closeOverlay();render();notify(`已模拟${scene.name} · ${lightingResultText(result)}`);
  Array.from(root.querySelectorAll('[data-light-scene]')).find(button=>button.dataset.lightScene===scene.id)?.focus({preventScroll:true});
 }};
}
listen(root,'click',event=>{
 if(production)return;
 const scene=event.target.closest('[data-light-scene]');if(scene){runLightingScene(scene.dataset.lightScene);return;}
 if(event.target.closest('[data-light-scene-list]'))openLightingScenes();
});

function keepEquipmentSelectionVisible(){
 const list=root.querySelector('.v2-equipment-list'),selected=list?.querySelector('.is-selected');if(!selected)return;
 const bounds=list.getBoundingClientRect(),item=selected.getBoundingClientRect();
 if(item.top<bounds.top)list.scrollTop+=item.top-bounds.top;
 else if(item.bottom>bounds.bottom)list.scrollTop+=item.bottom-bounds.bottom;
}
function equipmentKey(type){return `${state.site}:${type}`;}
function stableControlShortlist(devices,type,selectedId,limit,fill=false){
 const key=equipmentKey(type),seeds=fill?[...favoritesFor(type),...devices.map(device=>device.id)]:favoritesFor(type);
 const shortcuts=controlShortlist(devices,seeds,selectedId,limit,equipmentControl.shortcuts[key]);
 equipmentControl.shortcuts[key]=shortcuts.map(device=>device.id);
 return shortcuts;
}
function equipmentControlPanel(group){
 const key=equipmentKey(group.type),selected=group.devices.find(device=>device.id===equipmentControl.selected[key])||group.devices[0];
 const panel={groups:[group],activeType:group.type,production,esc,icon};
 if(!selected)return renderDeviceControlPanel({...panel,canConfigure:!!options.onOpenEngineering});
 equipmentControl.selected[key]=selected.id;
 return renderDeviceControlPanel({...panel,selectedId:selected.id,feedback:equipmentControl.feedback[equipmentKey(selected.id)],favorites:favoritesFor(group.type),shortcuts:stableControlShortlist(group.devices,group.type,selected.id,4,true),getStatus:effectiveStatus,getQuality:currentQuality,isBlocked:controlBlocked,runBusy:homeControlStatus.busy,canControl:!snapshot.preview&&!!options.linkageRuntime});
}
function selectEquipmentType(type){
 if(!deviceControlGroups(currentDevices(),{includeAir:production}).some(group=>group.type===type))return;
 equipmentControl.type=type;render();root.querySelector(`[data-equipment-tab="${type}"]`)?.focus({preventScroll:true});
}
listen(root,'keydown',event=>{
 const tab=event.target.closest('[data-equipment-tab]');if(!tab||!['ArrowLeft','ArrowRight','Home','End'].includes(event.key))return;
 const groups=deviceControlGroups(currentDevices(),{includeAir:production}),index=groups.findIndex(group=>group.type===tab.dataset.equipmentTab);
 const next=event.key==='Home'?0:event.key==='End'?groups.length-1:(index+(event.key==='ArrowRight'?1:-1)+groups.length)%groups.length;
 event.preventDefault();selectEquipmentType(groups[next].type);
});
listen(root,'click',event=>{
 if(production)return;
 const tab=event.target.closest('[data-equipment-tab]');if(tab){selectEquipmentType(tab.dataset.equipmentTab);return;}
 const item=event.target.closest('[data-equipment-select]');
 if(item){const device=deviceById(item.dataset.equipmentSelect);if(!device)return;equipmentControl.type=device.type;equipmentControl.selected[equipmentKey(device.type)]=device.id;render();root.querySelector(`[data-equipment-select="${device.id}"]`)?.focus({preventScroll:true});return;}
 const regionLink=event.target.closest('[data-region-control]');
 if(regionLink){const device=deviceById(regionLink.dataset.regionControl);if(!device)return;equipmentControl.type=device.type;equipmentControl.selected[equipmentKey(device.type)]=device.id;closeOverlay();render();root.querySelector(`[data-equipment-select="${device.id}"]`)?.focus({preventScroll:true});return;}
 const adjust=event.target.closest('[data-equipment-adjust]');if(adjust&&!adjust.disabled){openEquipmentSettings(adjust.dataset.equipmentAdjust);return;}
 const run=event.target.closest('[data-equipment-run]');if(!run||run.disabled)return;
 requestControl(()=>equipmentRunPlan(run.dataset.equipmentRun,run.dataset.runValue==='on'));
});
function writableEquipment(id){
 const device=deviceById(id);
 return device&&currentQuality(device).valid&&effectiveStatus(device)==='normal'&&device.control?.writable===true?device:null;
}
function equipmentRunPlan(id,on){
 const device=writableEquipment(id);
 if(!device||device.type==='pump'&&device.control.mode!=='手动'||controlOn(device)===on)return null;
 const action=on?'启动设备':'停止设备',expected=on?'运行':'待机';
 return {action,rows:[controlRow(device,expected)],execute(){
  const outcome=state.controlOutcome==='partial'?'unanswered':'success';
  if(outcome==='success')state.controlValues[equipmentKey(device.id)]={...state.controlValues[equipmentKey(device.id)],value:expected};
  recordLocalOperation(action,[{id:device.id,name:device.name,outcome,before:device.value,expected,observed:deviceById(device.id).value}]);
  equipmentControl.feedback[equipmentKey(device.id)]=outcome==='success'?`已模拟${on?'启动':'停止'} · ${device.name}`:'模拟未响应 · 执行结果未知，原状态保留';
  render();if(refreshIncidentAfterAction())return;
  root.querySelector(controlBlocked(device)?`[data-pending-device="${device.id}"]`:`[data-equipment-run="${device.id}"][data-run-value="${on?'off':'on'}"]`)?.focus({preventScroll:true});
 }};
}
listen(root,'submit',event=>{
 const form=event.target.closest('[data-equipment-settings]');if(!form||production)return;event.preventDefault();
 const device=writableEquipment(form.dataset.equipmentSettings);if(!device)return;
 const mode=form.querySelector('[name="mode"]')?.value||device.control.mode,targetInput=form.querySelector('[name="target"]');
 if(targetInput&&targetInput.value==='')return;
 const target=targetInput?Number(targetInput.value):undefined;
 requestControl(()=>equipmentSettingsPlan(device.id,mode,target));
});
function equipmentSettingsPlan(id,mode,target){
 const device=writableEquipment(id);if(!device)return null;
 const hasTarget=target!==undefined;
 if(device.control.modes?.length&&!device.control.modes.includes(mode)||hasTarget&&(!Number.isFinite(target)||target<device.control.minimum||target>device.control.maximum))return null;
 const expected=mode+(hasTarget?' / '+target+(device.control.targetUnit||'℃'):'');
 return {action:'调整设备参数',detail:device.type==='pump'?'切换模式后保留当前启停状态；手动模式下可单独启停。':'应用本次模式与设定值。',rows:[controlRow(device,expected)],execute(){
  if(state.controlOutcome==='partial')equipmentControl.feedback[equipmentKey(device.id)]='模拟未响应 · 设置结果未知，原参数保留';
  else{
   const control={...device.control,mode,...(hasTarget?{target}:{})};
   state.controlValues[equipmentKey(device.id)]={...state.controlValues[equipmentKey(device.id)],control,secondary:`${mode}${hasTarget?' / '+target+(control.targetUnit||'℃'):'模式 · 无故障'}`};
   equipmentControl.feedback[equipmentKey(device.id)]=`已模拟应用 · ${expected}`;
  }
  recordLocalOperation('调整设备参数',[{id:device.id,name:device.name,outcome:state.controlOutcome==='partial'?'unanswered':'success',expected,observed:deviceById(device.id).control.mode+(hasTarget?' / '+deviceById(device.id).control.target+(device.control.targetUnit||'℃'):'')}],expected);
  closeOverlay();render();if(refreshIncidentAfterAction(false))return;
  root.querySelector(controlBlocked(device)?`[data-pending-device="${device.id}"]`:`[data-equipment-adjust="${device.id}"]`)?.focus({preventScroll:true});
 }};
}

function currentIncident(){
 if(production||!incidentContext||incidentContext.siteId!==state.site)return null;
 const device=deviceById(incidentContext.deviceId);if(!device)return null;
 const alarm=currentAlarms().find(item=>item.id===incidentContext.alarmId)||incidentForDevice(currentAlarms(),device.id);
 return {device,alarm};
}
function incidentOperationId(entries){
 const incident=currentIncident();if(!incident)return '';
 const related=new Set(relatedIncidentDevices(incident.device,currentDevices()).map(device=>device.id));
 return entries.some(entry=>related.has(entry.id))?incidentContext.alarmId||incidentContext.deviceId:'';
}
function stationSelectedDevice(){
 if(production)return null;
 const device=deviceById(state.selected);
 if(!device||state.overviewModule!=='all'&&device.module!==state.overviewModule)return null;
 return (state.overviewScope!=='station'||stationSceneMeasurements([device]).length>0)?device:null;
}
function stationHasSelection(){return !production&&!!(currentStationRegion()||currentIncident()||stationSelectedDevice());}
function stationSelectionMarkup(){
 if(currentStationRegion())return incidentFocusMarkup()||'<span class="station-region-focus-note">点“定位”查看楼层位置，点“去控制”选择右侧控制设备。</span>';
 const incident=currentIncident(),device=stationSelectedDevice();
 if(!device||incident?.device.id===device.id)return incidentFocusMarkup();
 const known=currentQuality(device).valid&&effectiveStatus(device)!=='offline';
 const control=['air','pump','dehumidifier','heater','light','door'].includes(device.type);
 const insight=known&&state.overviewScope==='station'?measurementInsight(device,'value'):null;
 return `<div class="station-selection"><div class="station-selection-copy"><div class="station-selection-title"><strong>${esc(deviceDisplayName(device))}</strong><span>${state.overviewScope==='station'?'监测对象 1# 主变 · 采集位置 ':''}${device.floor??'—'}F · ${esc(device.room)}</span>${statusBadge(device)}</div><small>${known?esc(deviceReadingText(device))+(insight?.available?' · '+esc(insight.label):''):'当前数据待同步'} · 质量 ${esc(currentQuality(device).label)} · 源时间 ${known?esc(sourceTimeText(device)):'待同步'}</small></div><div class="station-selection-actions"><button class="link-button" data-device="${esc(device.id)}">设备详情 ${icon('arrow')}</button>${control?`<button class="button" data-station-control="${esc(device.id)}" aria-label="去控制${esc(deviceDisplayName(device))}">去控制 ${icon('arrow')}</button>`:effectiveStatus(device)!=='normal'?`<button class="link-button" data-incident-device="${esc(device.id)}">判断与处理</button>`:''}${incident?'<button class="link-button" data-incident-resume>继续处置</button>':''}<button class="link-button" data-station-selection-clear>清除选择</button></div></div>`;
}
listen(root,'click',event=>{
 if(production)return;
 const clear=event.target.closest('[data-station-selection-clear]');if(clear){state.selected=null;render();root.querySelector(`[data-overview-scope="${state.overviewScope}"]`)?.focus({preventScroll:true});return;}
 const button=event.target.closest('[data-station-control]');if(!button)return;
 const device=deviceById(button.dataset.stationControl);if(!device||state.view!=='overview')return;
 if(device.type==='light'){equipmentControl.selected[equipmentKey('light')]=device.id;render();openLightingDevice(device.id);return;}
 if(device.type==='door'){root.querySelector(`[data-door-row="${device.id}"]`)?.focus({preventScroll:true});return;}
 if(!deviceControlGroups(currentDevices(),{includeAir:production}).some(group=>group.type===device.type))return;
 equipmentControl.type=device.type;equipmentControl.selected[equipmentKey(device.type)]=device.id;render();
 root.querySelector(`[data-equipment-select="${device.id}"]`)?.focus({preventScroll:true});
});
function incidentFocusMarkup(){
 const incident=currentIncident();if(!incident)return '';
 return `<div class="incident-focus-strip"><span>${icon('pin')}<strong>${esc(incident.device.name)}</strong><small>${incident.device.floor}F · ${esc(incident.device.room)}</small></span><button class="link-button" data-incident-resume>继续处置 ${icon('arrow')}</button><button class="link-button" data-incident-clear>清除定位</button></div>`;
}
function openIncident(deviceId,alarmId='',tab){
 const device=deviceById(deviceId);if(production||!device)return;state.drawer=null;
 const alarm=currentAlarms().find(item=>item.id===alarmId&&item.device===deviceId)||incidentForDevice(currentAlarms(),deviceId);
 if(incidentContext?.siteId!==state.site||incidentContext?.deviceId!==deviceId||incidentContext?.alarmId!==(alarm?.id||''))incidentContext={siteId:state.site,deviceId,alarmId:alarm?.id||'',tab:'assessment',checkedAt:''};
 if(tab)incidentContext.tab=tab;
 const quality=currentQuality(device),known=quality.valid&&effectiveStatus(device)!=='offline';
 const metric=alarm?.title.includes('湿度')?'humidity':device.type==='sensor'?'temperature':'value';
 const related=relatedIncidentDevices(device,currentDevices()).map(target=>({device:target,known:currentQuality(target).valid&&effectiveStatus(target)!=='offline',status:effectiveStatus(target)}));
 const relatedIds=new Set(related.map(item=>item.device.id));
 const operations=localOperations.list({siteId:state.site}).filter(record=>record.incidentId===(alarm?.id||deviceId)).map(record=>({...record,entries:record.entries.filter(entry=>relatedIds.has(entry.id))})).filter(record=>record.entries.length);
 const insight=device.type==='sensor'||device.type==='quantity'?measurementInsight(device,metric,!known):null;
 const contextReadings=device.type==='water'?currentDevices('water').filter(target=>target.type==='quantity'&&target.floor===device.floor&&target.room===device.room).map(target=>({name:target.name,value:currentQuality(target).valid?target.value+(target.unit||''):'—',hint:currentQuality(target).valid?measurementInsight(target,'value').label:'数据待同步'})):[];
 const model={device,alarm,quality,known,metric,insight,related,operations,contextReadings,tab:incidentContext.tab,duration:incidentDuration(alarm,device,known),checkedAt:incidentContext.checkedAt,verification:incidentVerification(alarm,known&&related.every(item=>item.known),operations)};
 openOverlay(renderIncidentDrawer(model,{esc,icon,badge,trend:id=>trendChart(id),isBlocked:controlBlocked}));
 if(tab)requestAnimationFrame(()=>root.querySelector(`.incident-tabs [data-incident-tab="${incidentContext?.tab}"]`)?.focus({preventScroll:true}));
}
function locateIncident(){
 const incident=currentIncident();if(!incident)return;
 if(incident.device.placed===false){notify('该设备尚未放置，已保留处置入口；位置待配置。');return;}
 closeOverlay();stationWorkspace.regionKey=null;state.view='overview';state.homeDiagram=null;state.overviewLayout='station';state.overviewScope=incident.device.floor===2?'floor2':'floor1';state.overviewModule='all';state.selected=incident.device.id;
 window.location.hash='overview';render();
 root.querySelector(`[data-marker="${incident.device.id}"]`)?.focus({preventScroll:true});
}
function refreshIncidentAfterAction(verification=true){
 if(!incidentContext?.returnTo||!currentIncident())return false;
 incidentContext.returnTo=false;
 openIncident(incidentContext.deviceId,incidentContext.alarmId,verification?'verification':'assessment');return true;
}
listen(root,'click',event=>{
 if(production)return;
 const button=event.target.closest('[data-incident],[data-incident-device],[data-incident-position],[data-incident-tab],[data-incident-locate],[data-incident-resume],[data-incident-clear],[data-incident-ack],[data-incident-recheck]');if(!button||button.disabled)return;
 if(button.hasAttribute('data-incident')||button.hasAttribute('data-incident-position')){
  const alarm=currentAlarms().find(item=>item.id===(button.dataset.incident||button.dataset.incidentPosition));if(!alarm)return;
  openIncident(alarm.device,alarm.id);if(button.hasAttribute('data-incident-position'))locateIncident();return;
 }
 if(button.dataset.incidentDevice){openIncident(button.dataset.incidentDevice);return;}
 const incident=currentIncident();if(!incident)return;
 if(button.hasAttribute('data-incident-locate')){locateIncident();return;}
 if(button.hasAttribute('data-incident-clear')){incidentContext=null;stationWorkspace.regionKey=null;state.selected=null;state.overviewScope='station';state.overviewModule='all';render();return;}
 if(button.hasAttribute('data-incident-ack')){openSharedAlarms();return;}
 if(button.hasAttribute('data-incident-recheck'))incidentContext.checkedAt=new Date().toLocaleTimeString('zh-CN',{hour12:false,timeZone:'Asia/Shanghai'});
 openIncident(incident.device.id,incident.alarm?.id,button.hasAttribute('data-incident-recheck')?'verification':button.dataset.incidentTab||incidentContext.tab);
});
listen(root,'keydown',event=>{
 const button=event.target.closest('.incident-tabs [data-incident-tab]');if(!button||!['ArrowLeft','ArrowRight','Home','End'].includes(event.key)||!currentIncident())return;
 event.preventDefault();const tab=event.key==='Home'?'assessment':event.key==='End'?'verification':button.dataset.incidentTab==='assessment'?'verification':'assessment';
 openIncident(incidentContext.deviceId,incidentContext.alarmId,tab);root.querySelector(`[data-incident-tab="${tab}"]`)?.focus({preventScroll:true});
});
function recordLocalOperation(action,entries,detail=''){
 for(const entry of entries)if(entry.outcome==='success')state.controlValues[equipmentKey(entry.id)]={...state.controlValues[equipmentKey(entry.id)],controlSource:'本页人工'};
 localOperations.append({siteId:state.site,incidentId:incidentOperationId(entries),action,detail,time:new Date().toLocaleTimeString('zh-CN',{hour12:false,timeZone:'Asia/Shanghai'}),entries:entries.map(entry=>({...entry,type:deviceById(entry.id)?.type||''}))});
}
function favoritesFor(type){
 if(production)return controlDevices(type).map(device=>device.id);
 const key=equipmentKey(type);
 if(!Object.hasOwn(controlFavorites,key))controlFavorites[key]=type==='light'?['l7','l4','l1','l3','l5','l6']:controlDevices(type).slice(0,2).map(device=>device.id);
 return controlFavorites[key];
}
function lightingSelection(){return equipmentControl.selected[equipmentKey('light')]||'';}
function pendingCount(){return unresolvedOperations(localOperations.list({siteId:state.site})).reduce((sum,record)=>sum+record.entries.length,0);}
function canRecordOperation(){if(localOperations.canAppend())return true;notify('本页待核查记录已满，演示操作暂停；未知结果不会被覆盖。');return false;}
function openDevicePicker(type,area='all'){
 const label={light:'照明回路',air:'空调',pump:'排水泵',dehumidifier:'除湿机',heater:'采暖设备'}[type];if(!label)return;
 controlPicker={type,label,area,search:'',favoritesOnly:false};
 openControlContext('全部设备 · '+label,'<div id="v2-control-picker"></div>');
 updateControlPicker();requestAnimationFrame(()=>root.querySelector('[data-control-search]')?.focus());
}
function updateControlPicker(){
 const target=root.querySelector('#v2-control-picker');if(!target||!controlPicker)return;
 writeHTML(target,renderControlPicker({...controlPicker,devices:controlDevices(controlPicker.type),favorites:favoritesFor(controlPicker.type),selectedId:equipmentControl.selected[equipmentKey(controlPicker.type)],getQuality:currentQuality,getStatus:effectiveStatus,esc,icon}));
}
function openPendingOperations(deviceIds=[]){
 pendingDeviceIds=[...deviceIds];
 const records=unresolvedOperations(localOperations.list({siteId:state.site})).map(record=>({...record,entries:record.entries.filter(entry=>!deviceIds.length||deviceIds.includes(entry.id))})).filter(record=>record.entries.length);
 openControlContext('待核查操作',renderPendingOperations(records,currentDevices(),{esc,icon,getQuality:currentQuality,getStatus:effectiveStatus}));
}
function openDeviceMode(id){const device=deviceById(id);if(!device)return;const known=currentQuality(device).valid&&effectiveStatus(device)!=='offline';openControlContext('控制模式与策略',`<div class="v2-policy-scope">${icon('devices')}${esc(device.name)}</div>${renderControlMode(device,known,{esc})}${controlBlocked(device)?pendingDeviceButton(id):device.control?.modes?.includes('自动')?`<button class="button" data-control-auto="${esc(id)}" ${!known||effectiveStatus(device)!=='normal'||device.control.writable!==true||device.control.mode==='自动'?'disabled':''}>恢复设备自动</button>`:''}<p class="v2-context-note">恢复自动保留当前启停状态，设备后续动作由本地控制器决定；不会启动本原型的定时策略。</p><button class="link-button" data-runtime-policy="${esc(device.type)}" data-runtime-device="${esc(id)}">查看策略接入状态 ${icon('arrow')}</button>`);}
listen(root,'input',event=>{
 if(!event.target.matches('[data-control-search]')||!controlPicker)return;
 controlPicker.search=event.target.value;
 // Preserve the active input and caret while replacing only the result list.
 const holder=document.createElement('div');holder.innerHTML=renderControlPicker({...controlPicker,devices:controlDevices(controlPicker.type),favorites:favoritesFor(controlPicker.type),selectedId:equipmentControl.selected[equipmentKey(controlPicker.type)],getQuality:currentQuality,getStatus:effectiveStatus,esc,icon});
 writeHTML(root.querySelector('.v2-picker-results'),holder.querySelector('.v2-picker-results').innerHTML);
 root.querySelector('.v2-picker-meta>span').textContent=holder.querySelector('.v2-picker-meta>span').textContent;
});
listen(root,'change',event=>{
 if(!controlPicker||!root.querySelector('#v2-control-picker'))return;
 if(event.target.matches('[data-control-area]'))controlPicker.area=event.target.value;
 else if(event.target.matches('[data-control-favorites]'))controlPicker.favoritesOnly=event.target.checked;
 else return;
 const selector=event.target.matches('[data-control-area]')?'[data-control-area]':'[data-control-favorites]';updateControlPicker();root.querySelector(selector)?.focus();
});
listen(root,'click',event=>{
 if(production)return;
 const shortcut=event.target.closest('[data-lighting-shortcut]');if(shortcut){equipmentControl.selected[equipmentKey('light')]=shortcut.dataset.lightingShortcut;render();openLightingDevice(shortcut.dataset.lightingShortcut);return;}
 const picker=event.target.closest('[data-equipment-picker]');if(picker){openDevicePicker(picker.dataset.equipmentPicker);return;}
 const mode=event.target.closest('[data-control-mode]');if(mode){openDeviceMode(mode.dataset.controlMode);return;}
 const auto=event.target.closest('[data-control-auto]');if(auto&&!auto.disabled){requestControl(()=>equipmentAutoPlan(auto.dataset.controlAuto));return;}
 const pending=event.target.closest('[data-pending-device]');if(pending){openPendingOperations([pending.dataset.pendingDevice]);return;}
 if(event.target.closest('[data-pending-open]')){openPendingOperations();return;}
 if(event.target.closest('[data-pending-recheck]')){openPendingOperations(pendingDeviceIds);root.querySelector('[data-pending-read-time]').textContent='已读取本页快照 · '+new Date().toLocaleTimeString('zh-CN',{hour12:false})+'；源时间未更新，未知结果继续保留。';return;}
 const incident=event.target.closest('[data-pending-incident]');if(incident){const record=localOperations.list({siteId:state.site}).find(record=>record.id===Number(incident.dataset.pendingIncident));const alarm=currentAlarms().find(alarm=>alarm.id===record?.incidentId);if(alarm)openIncident(alarm.device,alarm.id,'verification');else if(deviceById(record?.incidentId))openIncident(record.incidentId,'','verification');return;}
 const favorite=event.target.closest('[data-control-favorite]');if(favorite&&controlPicker){const id=favorite.dataset.controlFavorite,device=deviceById(id);if(!device)return;const key=equipmentKey(device.type),ids=favoritesFor(device.type);controlFavorites[key]=ids.includes(id)?ids.filter(value=>value!==id):[...ids,id].slice(0,100);delete equipmentControl.shortcuts[key];try{window.localStorage.setItem('powercomm.aux-review.v2.favorites',JSON.stringify(controlFavorites));}catch{notify('常用设备仅在本页保留，浏览器存储不可用。');}render();updateControlPicker();(root.querySelector(`[data-control-favorite="${id}"]`)||root.querySelector('[data-control-search]'))?.focus();return;}
 if(event.target.closest('[data-control-filter-reset]')&&controlPicker){controlPicker.search='';controlPicker.area='all';controlPicker.favoritesOnly=false;updateControlPicker();root.querySelector('[data-control-search]')?.focus();return;}
 const pick=event.target.closest('[data-control-pick]');if(pick){const device=deviceById(pick.dataset.controlPick);if(!device)return;equipmentControl.selected[equipmentKey(device.type)]=device.id;closeOverlay();if(device.type==='light'){render();root.querySelector(`[data-lighting-shortcut="${device.id}"]`)?.focus({preventScroll:true});openLightingDevice(device.id);}else{equipmentControl.type=device.type;render();root.querySelector(`[data-equipment-select="${device.id}"]`)?.focus({preventScroll:true});}return;}
});
function openLightingDevice(id){const device=deviceById(id);if(!device)return;openControlContext('照明回路控制',`<div class="v2-policy-scope">${icon('lighting')}${esc(device.name)}</div><p class="v2-context-note">${device.floor??'—'}F · ${esc(device.room)}${device.dutyLighting?' · 值守回路，批量关灯默认保留':''}</p><dl class="v2-policy-facts"><div><dt>当前状态</dt><dd>${currentQuality(device).valid?esc(device.value):'数据未知'}</dd></div><div><dt>控制来源</dt><dd>${esc(device.controlSource||'设备快照')}</dd></div></dl><div class="v2-light-device-actions">${controlBlocked(device)?pendingDeviceButton(id):controlButton('开灯','light',true,id)+controlButton('关灯','light',false,id)}</div><p class="v2-context-note">单回路操作只改变即时模拟状态；定时策略未接入。</p><button class="link-button" data-control-list="light">返回设备列表 ${icon('arrow')}</button>`);}
function openControlContext(title,body){
 state.drawer=null;
 openOverlay(`<section class="drawer v2-control-context-drawer" role="dialog" aria-modal="true" aria-labelledby="v2-control-context-title"><div class="drawer-head"><div><h2 id="v2-control-context-title">${esc(title)}</h2><p class="small muted">${esc(site().name)}</p></div><button class="close" data-action="close" aria-label="关闭控制详情">${icon('close')}</button></div><div class="drawer-body">${body}</div><div class="v2-context-footer"><button class="button" data-action="close">返回运行画面</button></div></section>`);
}
function openRuntimePolicy(scope,deviceId){
 const device=deviceById(deviceId);
 const devices=currentDevices().filter(item=>scope==='all'||(scope==='security'?['door','infrared'].includes(item.type):item.type===scope));
 openControlContext(scope==='all'?'策略执行':'生效策略',renderPolicyStatus({scope,device,devices,known:device&&currentQuality(device).valid&&effectiveStatus(device)!=='offline',esc,icon}));
}
function openOperationHistory(scope,deviceId){
 const records=localOperations.list({siteId:state.site,scope,deviceId});
 openControlContext('本页操作记录',`${deviceId?`<div class="v2-policy-scope">${icon('devices')}${esc(deviceById(deviceId)?.name||'所选设备')}</div>`:''}${renderOperationHistory(records,{esc,icon})}`);
}
function openEquipmentSettings(id){
 const device=deviceById(id);
 if(controlBlocked(device)){openPendingOperations([id]);return;}
 if(!device||!currentQuality(device).valid||effectiveStatus(device)!=='normal'||device.control?.writable!==true)return;
 const control=device.control;
 modal('调整设备参数',`<div class="v2-adjust-context"><strong>${esc(device.name)}</strong><span>${device.floor??'—'}F · ${esc(device.room)}</span></div>${renderControlMode(device,true,{esc})}<p class="v2-context-note">应用后仅更新本页模拟状态。</p><form id="v2-equipment-adjust-form" class="v2-adjust-form" data-equipment-settings="${esc(id)}">${control.modes?.length?`<label>模式<select name="mode" aria-label="${esc(device.name)}模式">${control.modes.map(mode=>`<option value="${esc(mode)}" ${mode===control.mode?'selected':''}>${esc(mode)}</option>`).join('')}</select></label>`:''}${Number.isFinite(control.target)?`<label>设定温度 / ${esc(control.targetUnit||'℃')}<input required type="number" name="target" aria-label="${esc(device.name)}设定值" min="${control.minimum}" max="${control.maximum}" step="1" value="${control.target}"><small>范围 ${control.minimum}–${control.maximum}${esc(control.targetUnit||'℃')}</small></label>`:''}${device.type==='pump'?'<p class="v2-context-note">自动模式下人工启停不可用，切换为手动并应用后可操作。</p>':''}</form>`,`<button class="button" data-action="close">取消</button><button class="button primary" type="submit" form="v2-equipment-adjust-form">应用设置</button>`);
}
listen(root,'click',event=>{
 if(production)return;
 for(const menu of root.querySelectorAll('.v2-card-menu[open]'))if(!menu.contains(event.target))menu.open=false;
 const policy=event.target.closest('[data-runtime-policy]');
 if(policy){for(const menu of root.querySelectorAll('.v2-card-menu[open]'))menu.open=false;openRuntimePolicy(policy.dataset.runtimePolicy,policy.dataset.runtimeDevice);return;}
 const history=event.target.closest('[data-operation-history]');
 if(history){for(const menu of root.querySelectorAll('.v2-card-menu[open]'))menu.open=false;openOperationHistory(history.dataset.operationHistory,history.dataset.runtimeDevice);}
});
listen(root,'keydown',event=>{
 if(event.key==='Escape')for(const menu of root.querySelectorAll('.v2-card-menu[open]')){menu.open=false;menu.querySelector('summary')?.focus({preventScroll:true});}
});

function openControlList(type,regionKey){openDevicePicker(type,regionKey||'all');}

function openControlResult(type){
 const group=QUICK_CONTROL_GROUPS.find(group=>group.type===type),result=state.controlResults[state.site+':'+type];if(!group||!result)return;
 modal(`${group.title} · 模拟执行结果`,`<div class="v2-env-detail-summary"><span>${esc(result.action)} · ${esc(result.time)}</span><span>成功 ${result.succeeded}</span><span class="text-amber">失败 ${result.failed} · 未响应 ${result.unanswered}</span>${result.kept?`<span>保持 ${result.kept}</span>`:''}${result.skipped?`<span>未执行 ${result.skipped}</span>`:''}</div><p class="v2-env-detail-note">仅本页模拟。未响应表示执行结果未知，未更新为成功状态。</p><div class="table-wrap"><table aria-label="模拟批量执行结果"><thead><tr><th>设备</th><th>结果</th><th>说明</th></tr></thead><tbody>${result.entries.map(entry=>`<tr><td>${esc(entry.name)}</td><td>${badge({success:'成功',failed:'失败',unanswered:'未响应',kept:'保持现状',skipped:'未执行'}[entry.outcome],['success','kept'].includes(entry.outcome)?'':'warning')}</td><td>${{success:'模拟状态已更新',failed:'模拟设备拒绝 · 状态未改变',unanswered:'模拟回执超时 · 结果待核查',kept:'不发送动作，保留当前状态',skipped:'数据无效，未发送动作'}[entry.outcome]}</td></tr>`).join('')}</tbody></table></div>`,button('关闭','close'));
}
listen(root,'click',event=>{
 const link=event.target.closest('[data-control-list],[data-control-result]');if(link&&!production){if(link.dataset.controlList)openControlList(link.dataset.controlList,link.dataset.controlRegion);else openControlResult(link.dataset.controlResult);return;}
 const button=event.target.closest('[data-demo-control]');if(!button||button.disabled||production)return;
 const type=button.dataset.demoControl,on=button.dataset.demoValue==='on',id=button.dataset.demoDevice,inline=button.hasAttribute('data-demo-inline');
 requestControl(()=>quickControlPlan(type,on,id,inline),{confirm:type!=='light'||!id});
});
function quickControlPlan(type,on,id,inline){
 if(!['door','light'].includes(type))return null;
 const all=controlDevices(type).filter(d=>(!id||d.id===id)&&(id||type!=='light'||on||!d.dutyLighting)),devices=type==='door'?all:summarizeQuickControl(all,effectiveStatus).eligible;
 if(!devices.length||devices.some(controlUnknown))return null;
 const value=on?'开启':'关闭';
 const action=type==='door'?(on?'开门':'关门'):(id?deviceDisplayName(devices[0])+(on?'开灯':'关灯'):(on?'全部开灯':'关闭非值守灯'));
 const kept=type==='light'&&!on&&!id?controlDevices(type).filter(device=>device.dutyLighting):[];
 const skipped=all.filter(device=>!devices.some(target=>target.id===device.id));
 return {action,lockTargets:all,rows:[...devices.map(device=>controlRow(device,value)),...kept.map(device=>controlRow(device,'保持现状','keep','值守回路不参与批量关灯')),...skipped.map(device=>controlRow(device,'不执行','skip','数据无效或设备异常'))],execute(){
  const entries=devices.map((d,index)=>{
   const outcome=type==='door'&&state.controlOutcome==='partial'?'unanswered':type!=='door'&&state.controlOutcome==='partial'?(index===devices.length-1?'unanswered':index===devices.length-2?'failed':'success'):'success';
   if(outcome==='success')state.controlValues[state.site+':'+d.id]={...state.controlValues[state.site+':'+d.id],value};
   return {id:d.id,name:deviceDisplayName(d),outcome,before:d.value,expected:value,observed:deviceById(d.id).value};
  });
  for(const device of kept)entries.push({id:device.id,name:device.name,outcome:'kept'});
  for(const device of skipped)entries.push({id:device.id,name:device.name,outcome:'skipped'});
  const result={kept:kept.length,skipped:skipped.length,action,time:new Date().toLocaleTimeString('zh-CN',{hour12:false}),entries,succeeded:entries.filter(entry=>entry.outcome==='success').length,failed:entries.filter(entry=>entry.outcome==='failed').length,unanswered:entries.filter(entry=>entry.outcome==='unanswered').length};
  if(type!=='door')state.controlResults[state.site+':'+type]=result;
  recordLocalOperation(action,entries);
  state.controlFeedback=`已模拟${action} · ${lightingResultText(result)}`;
  if(inline&&type==='light'&&id)equipmentControl.selected[equipmentKey('light')]=id;
  render();notify(state.controlFeedback);
  if(inline){root.querySelector(controlBlocked(devices[0])?`[data-pending-device="${id}"]`:`[data-demo-inline][data-demo-device="${id}"]`)?.focus({preventScroll:true});return;}
  if(refreshIncidentAfterAction())return;if(type==='light'&&id){openLightingDevice(id);return;}
  root.querySelector(id&&controlBlocked(devices[0])?`[data-pending-device="${id}"]`:`[data-demo-control="${type}"][data-demo-value="${on?'off':'on'}"]${id?`[data-demo-device="${id}"]`:':not([data-demo-device])'}`)?.focus({preventScroll:true});
 }};
}
function equipmentAutoPlan(id){
 const device=writableEquipment(id);if(!device||!device.control.modes?.includes('自动')||device.control.mode==='自动')return null;
 return {action:'恢复设备自动',detail:'保留当前启停状态，后续动作由设备本地控制器决定；本原型不执行定时策略。',rows:[controlRow(device,'自动模式 · 启停状态保留')],execute(){
  const outcome=state.controlOutcome==='partial'?'unanswered':'success';
  if(outcome==='success')state.controlValues[equipmentKey(device.id)]={...state.controlValues[equipmentKey(device.id)],control:{...device.control,mode:'自动'},secondary:'自动模式'};
  recordLocalOperation('恢复设备自动',[{id:device.id,name:device.name,outcome,expected:'自动模式',observed:deviceById(device.id).control.mode}]);
  equipmentControl.feedback[equipmentKey(device.id)]=outcome==='success'?'已模拟恢复设备自动 · 启停状态保留':'恢复自动未响应 · 原模式保留';
  render();openDeviceMode(device.id);notify(equipmentControl.feedback[equipmentKey(device.id)]);
 }};
}

function stationUtilities(modules){if(production)return productionUtilities(modules);const lights=currentDevices('lighting'),water=currentDevices('water'),pumps=water.filter(d=>d.type==='pump'),level=water.find(d=>d.type==='quantity'),unknown=state.offline;const summaries=[];
 if(modules.includes('lighting'))summaries.push(`<button class="utility-summary" data-view="lighting"><span class="utility-title">${icon('lighting')}照明控制${icon('arrow')}</span><span class="utility-main"><b>${unknown?'—':lights.filter(d=>d.value==='开启'&&effectiveStatus(d)!=='offline').length}</b><small>回路开启</small></span><span class="utility-meta">${unknown?'数据未知 · 待同步':lights.filter(d=>d.value==='关闭').length+' 回路关闭 · '+lights.length+' 回路已配置'}</span></button>`);
 if(modules.includes('water'))summaries.push(`<button class="utility-summary" data-view="water"><span class="utility-title">${icon('drop')}给排水${icon('arrow')}</span><span class="utility-main"><b>${level?.value||'—'}</b><small>${level?.unit||''} ${unknown?'末次水位':'水位'}</small></span><span class="utility-meta">${unknown?'数据未知 · 待同步':pumps.filter(d=>d.value==='运行').length+' 泵运行 · '+pumps.filter(d=>d.value==='待机').length+' 泵待机'}</span></button>`);
 return summaries.length?`<section class="panel compact-panel station-utilities-panel"><div class="utility-grid">${summaries.join('')}</div></section>`:'';
}
function stationScene(){
 const devices=currentDevices();
 const catalog=stationRegionCatalog(),floors=catalog.floors,building=catalog.building,measurements=production?[]:stationSceneMeasurements(devices);
 const alarm=building.primary;
 const alarmDevice=alarm&&deviceById(alarm.device),alarmKnown=alarmDevice&&currentQuality(alarmDevice).valid&&effectiveStatus(alarmDevice)!=='offline';
 const monitoring=measurements.length?`<section class="station-live-card" aria-label="1号主变在线监测，场景对象示意绑定"><header><span class="scene-card-icon">${icon('chart')}</span><strong>1# 主变<small>在线监测</small></strong></header><div class="scene-measurements">${measurements.map(({device,label})=>{
  const insight=measurementInsight(device,'value',state.offline),selected=state.selected===device.id;
  return `<button class="scene-measurement ${selected?'selected':''}" data-select-device="${esc(device.id)}" aria-pressed="${selected}" aria-label="查看${esc(deviceDisplayName(device))}，${insight.available?esc(device.value+device.unit+'，'+insight.label):'数据待同步'}"><span>${esc(label)}</span><strong>${insight.available?esc(device.value):'—'}<small>${insight.available?esc(device.unit):''}</small></strong><small class="${insight.available&&insight.excess>0?'text-amber':''}">${insight.available&&insight.excess>0?esc(insight.label):insight.available&&insight.upper!==null?'上限 '+esc(insight.upper+insight.unit):insight.available?'未配阈值':'数据待同步'}</small><span class="scene-measurement-meter" aria-hidden="true">${insight.available&&insight.ratio!==null?`<i style="width:${insight.ratio}%;${insight.excess>0?'background:var(--amber)':''}"></i>`:''}</span></button>`;
 }).join('')}</div><footer>演示源 ${state.offline?'待同步':esc(latestSourceTimeText(measurements.map(item=>item.device)))}<span>点选查看 ${icon('arrow')}</span></footer></section><span class="scene-object-anchor main-transformer-anchor" aria-hidden="true"><i></i>1# 主变</span><span class="scene-connector transformer-connector" aria-hidden="true"></span>`:'';
 const areaButton=area=>`<button class="scene-zone-label scene-zone-button ${area.sceneClass} ${area.tone}" data-station-region="${esc(area.key)}" aria-label="查看${esc(area.label)}区域，${esc(area.headline)}">${area.key==='yard'?'<span>01</span>':area.key==='transformers'?'<span>02</span>':''}${esc(area.label)}${area.tone==='unbound'?'<small>未接入</small>':renderRegionStatus(area,stationRegionAPI(),true)}</button>`;
 const summaryHeader=production?'':`<header><button data-station-region="building" aria-label="查看控制楼区域详情"><span class="scene-card-icon">${icon('devices')}</span><strong>控制楼</strong>${icon('arrow')}</button>${renderRegionStatus(building,stationRegionAPI(),true)}</header>`;
 const floorEntries=floors.map(floor=>`<button class="station-floor-entry ${floor.tone}" data-overview-scope="floor${floor.floor}" aria-label="查看控制楼${floor.floor}层，${esc(floor.headline)}，${floor.active.length}条发生中告警，${floor.unknown.length}台数据未知"><strong>${floor.floor}F</strong><span><b>${esc(floor.headline)}</b><small>${floor.total}台设备 · ${floor.active.length}条发生中</small></span>${floor.unknown.length?`<span class="station-floor-unknown">${floor.unknown.length}未知</span>`:icon('arrow')}</button>`).join('');
 const incident=alarm&&alarmDevice?`<button class="scene-building-incident ${alarm.severity}" data-incident-position="${esc(alarm.id)}" aria-label="定位${esc(alarmDevice.name)}${esc(alarm.title)}"><span class="scene-incident-indicator">${icon('alarm')}</span><span><strong>${alarmKnown?'当前关注':'末次告警 · 待核查'}</strong><small title="${alarmDevice.floor==null?'':alarmDevice.floor+'F · '}${esc(alarmDevice.room)} · ${esc(alarm.title)}">${alarmDevice.floor==null?'':alarmDevice.floor+'F · '}${esc(alarmDevice.room)} · ${esc(alarm.title)}</small></span><span>定位 ${icon('arrow')}</span></button>`:'';
 const summary=summaryHeader||floorEntries||incident?`<section class="station-building-summary ${building.tone}" aria-label="控制楼楼层与区域风险">${summaryHeader}${floorEntries||(!production?'<p class="scene-empty-floor">暂无已配置楼层</p>':'')}${incident}</section>`:'';
 return `<div class="station-scene station-scene-enriched"><img class="station-scene-bg" src="${asset(state.view==='overview'?'station-overview-tech.png':'station-overview-v2.png')}" alt="变电站站区鸟瞰概念示意图，后方为室外配电区，中部为主变设备区，前方为控制楼与出入口" title="站区鸟瞰为概念示意，实际位置见工程底图"><span class="scene-direction">N ↑</span>${production?'':catalog.outdoor.map(areaButton).join('')}${monitoring}${summary}<div class="scene-foot-label">概念站区 · 区域状态来自工程目录 · 实际位置见工程底图</div></div>`;
}
function legacyStationScene(){const modules=production?state.modules[state.site].filter(module=>currentDevices(module).length):state.modules[state.site],positions={power:{x:20,y:30,label:'交直流电源'},general:{x:82,y:25,label:'其他设备'},environment:{x:31,y:59,label:'环境监测',device:state.site==='north'?'t2':'t1'},fire:{x:59,y:61,label:'消防系统',device:'f3'},security:{x:45,y:86,label:'安防系统',device:'s1'},monitoring:{x:47,y:28,label:'在线监测',device:'pd1'},lighting:{x:74,y:58,label:'照明控制',device:'l1'},water:{x:80,y:76,label:'给排水',device:state.site==='north'?'p2':'p1'}};return `<div class="station-scene"><img class="station-scene-bg" src="${asset(state.view==='overview'?'station-overview-tech.png':'station-overview-v2.png')}" alt="变电站站区鸟瞰概念示意图"><span class="scene-direction">N ↑</span>${modules.filter(m=>state.overviewModule==='all'||m===state.overviewModule).map(m=>{const p=positions[m],list=currentDevices(m),unknown=list.every(d=>effectiveStatus(d)==='offline'),bad=list.some(d=>['danger','warning'].includes(effectiveStatus(d))),tone=unknown?'offline':bad?list.some(d=>effectiveStatus(d)==='danger')?'danger':'warning':'normal';return `<button class="station-region-marker ${tone}" style="left:${p.x}%;top:${p.y}%" ${production?`data-view="${m}"`:`data-locate="${p.device}"`} aria-label="${p.label}区域，${unknown?'数据未知':bad?'存在异常':'数据正常'}，点击定位设备"><span class="station-region-dot">${icon(MODULES[m].icon)}</span><span class="station-region-label">${p.label}${badge(unknown?'未知':tone==='danger'?'告警':bad?'异常':production?'当前':'正常',unknown?'neutral':tone==='danger'?'danger':bad?'warning':'')}</span></button>`;}).join('')}<div class="station-building-label building-control">控制楼</div><div class="station-building-label building-transformer">主变区</div><div class="scene-foot-label">概念示意 / 非实测站区</div></div>`;}

function scheduleFit(){if(fitFrame!==null)return;fitFrame=window.requestAnimationFrame(()=>{fitFrame=null;if(!disposed)fitOverviewScenes();});}
function fitOverviewScenes(){
 for(const body of root.querySelectorAll('.station-view-body')){
  const canvas=body.querySelector('.station-scene,.site-plan');if(!canvas||canvas.dataset.publishedLocation)continue;
  if(production&&canvas.classList.contains('station-scene')){canvas.style.removeProperty('width');canvas.style.removeProperty('height');canvas.style.removeProperty('flex');continue;}
  const legend=body.querySelector('.map-legend'),ratio=canvas.classList.contains('station-scene')?1.5:960/560;
  const availableHeight=Math.max(140,body.clientHeight-(legend?.getBoundingClientRect().height||30)-8);
  const width=Math.min(body.clientWidth-8,availableHeight*ratio);
  canvas.style.width=width+'px';canvas.style.height=width/ratio+'px';canvas.style.flex='0 0 auto';
 }
 for(const body of root.querySelectorAll('.map-workspace .map-body')){
  const canvas=body.querySelector('.site-plan');if(!canvas||canvas.dataset.publishedLocation)continue;
  const style=getComputedStyle(body),note=body.querySelector('.plan-top-note'),legend=body.querySelector('.map-legend');
  const paddingX=parseFloat(style.paddingLeft)+parseFloat(style.paddingRight),paddingY=parseFloat(style.paddingTop)+parseFloat(style.paddingBottom);
  const gap=parseFloat(style.rowGap)||0,ratio=960/560;
  const margins=[note,legend].reduce((sum,e)=>{if(!e)return sum;const css=getComputedStyle(e);return sum+(parseFloat(css.marginTop)||0)+(parseFloat(css.marginBottom)||0);},0);
  const height=Math.max(0,body.clientHeight-paddingY-(note?.getBoundingClientRect().height||0)-(legend?.getBoundingClientRect().height||0)-margins-2*gap);
  const width=Math.max(0,Math.min(body.clientWidth-paddingX,height*ratio));
  if(matchMedia('(min-width:1001px)').matches){canvas.style.width=width+'px';canvas.style.height=width/ratio+'px';canvas.style.flex='0 0 auto';}
  else{canvas.style.removeProperty('width');canvas.style.removeProperty('height');canvas.style.removeProperty('flex');}
 }
}
listen(window,'resize',()=>requestAnimationFrame(fitOverviewScenes));

function loadAppearance(){
 try{
  const saved=JSON.parse(window.localStorage.getItem(storageKey)||'null');
  if(!saved)return;
  if(Array.isArray(saved.homePanels)&&saved.homePanels.every(id=>HOME_PANELS.some(panel=>panel.type===id)))homePanels=HOME_PANELS.map(panel=>panel.type).filter(id=>saved.homePanels.includes(id));
  const appearance=saved.appearance;
  if(appearance&&Object.hasOwn(APPEARANCE_PRESETS,appearance.theme)&&Object.hasOwn(NAV_STYLES,appearance.navStyle)&&['summary','illustrated'].includes(appearance.cardStyle)){
   const theme=saved.appearanceSchema===2||saved.appearanceSchema===3?appearance.theme:'tech';
   // The previous technology preset rendered the flat monitoring bar even with an angled preference.
   const navStyle=saved.appearanceSchema!==3&&theme==='tech'&&appearance.navStyle==='angled'?APPEARANCE_PRESETS.tech.navStyle:appearance.navStyle;
   state.appearance={theme,navStyle,cardStyle:appearance.cardStyle};
  }
  if(saved.overviewSchema===3&&['cards','station'].includes(saved.overviewLayout))state.overviewLayout=saved.overviewLayout;
  if(['cards','map'].includes(saved.defaultModuleMode))state.defaultModuleMode=saved.defaultModuleMode;
  for(const [id,mode] of Object.entries(saved.moduleModes||{}))if(MODULES[id]&&['cards','map'].includes(mode))state.moduleModes[id]=mode;
 }catch{}
}
function openPlacement(){
 if(!production){placement?.open();return;}
 const reference=navigationReference();
 if($('#overlay').querySelector('.aux-runtime-tools'))closeOverlay();
 if(options.canEditPlacement)options.onOpenEngineering?.({...reference,target:'placement',
  editPlacement:state.view!=='overview',fromMap:usesMapLayout()&&!state.drawer});
}
let professionalCache;
function professionalModel(){if(!professionalCache||professionalCache.devices!==DEVICES||professionalCache.site!==state.site||professionalCache.category!==state.equipmentCategory||professionalCache.filters!==state.professional||professionalCache.preview!==snapshot.preview)professionalCache={devices:DEVICES,site:state.site,category:state.equipmentCategory,filters:state.professional,preview:snapshot.preview,model:professionalOverview(currentDevices('water'),{stationId:state.site,category:state.equipmentCategory,filters:state.professional,preview:snapshot.preview})};return professionalCache.model;}
let topologyCache;
function topologyModel(){if(!topologyCache||topologyCache.devices!==DEVICES||topologyCache.site!==state.site||topologyCache.view!==state.view||topologyCache.filters!==state.topology)topologyCache={devices:DEVICES,site:state.site,view:state.view,filters:state.topology,model:auxiliaryTopology(currentDevices(state.view),{stationId:state.site,module:state.view,filters:state.topology})};return topologyCache.model;}
function allFiltered({includeNormal=false}={}){const allowed=production&&(topologyEnabled(state.view)||state.view==='water')?new Set((state.view==='water'?professionalModel():topologyModel()).matches.map(device=>device.id)):null;return currentDevices(state.view).filter(d=>(!allowed||allowed.has(d.id))&&(state.view!=='monitoring'||state.equipmentCategory==='all'||d.module===state.equipmentCategory)&&(state.view!=='environment'||state.environmentType==='all'||environmentTypeId(d)===state.environmentType)&&(state.region==='all'||d.room===state.region||state.view==='environment'&&d.locationContext?.key===state.region)&&(includeNormal||!state.abnormal||effectiveStatus(d)!=='normal')&&(!state.search||`${d.name} ${d.displayName||''} ${d.code} ${d.room}`.toLowerCase().includes(state.search.toLowerCase())));}
function moduleSupplementaryPoints(){
 if(topologyEnabled(state.view))return topologyPointIds(topologyModel(),{open:state.topologyOpen,filters:state.topology});
 if(state.view==='water')return professionalPointIds(professionalModel(),{open:state.professionalOpen,filters:state.professional});
 return [];
}
function devicePageSize(devices,capacity){
 const maxReadings=devices.reduce((max,device)=>Math.max(max,device.readings.length),1);
 const availablePoints=auxiliaryPointBudget-new Set(moduleSupplementaryPoints()).size;
 return Math.max(1,Math.min(capacity,Math.floor(availablePoints/maxReadings)));
}
function deviceListLivePoints(){
 const points=new Set(moduleSupplementaryPoints());
 if(points.size>auxiliaryPointBudget)return null;
 // Keep normal devices subscribed while the attention filter is active so that
 // a later state change can bring them back into the matching list.
 for(const device of allFiltered({includeNormal:true})){
  for(const reading of device.readings){
   if(reading.pointId)points.add(reading.pointId);
   if(points.size>auxiliaryPointBudget)return null;
  }
 }
 return [...points];
}
function deviceListPage(devices=allFiltered()){
 const size=devicePageSize(devices,listCapacity),pages=Math.max(1,Math.ceil(devices.length/size));
 state.page=selectedPage(devices,listTarget,size)??Math.min(state.page,pages-1);
 listTarget='';
 return {devices:devices.slice(state.page*size,(state.page+1)*size),total:devices.length,pages};
}
function fitDeviceList(){
 if(!listViewport?.clientHeight)return;
 const headerHeight=listViewport.querySelector('thead').getBoundingClientRect().height;
 const rowHeight=parseFloat(window.getComputedStyle(listViewport).getPropertyValue('--device-list-row-height'));
 const capacity=rowHeight?Math.max(1,Math.min(maxListCapacity,Math.floor((listViewport.clientHeight-headerHeight)/rowHeight))):defaultListCapacity;
 if(capacity===listCapacity)return;
 const devices=allFiltered(),previousCapacity=listCapacity,first=state.page*devicePageSize(devices,listCapacity);
 listCapacity=capacity;
 const selected=devices.findIndex(d=>d.id===state.selected);
 const anchor=selected>=first&&selected<first+devicePageSize(devices,previousCapacity)?selected:first;
 state.page=Math.floor(anchor/devicePageSize(devices,capacity));
 revealKey='';
 render(false);
}
function productionPager({total,pages}){
 if(!total)return '';
 return `<div class="table-foot"><span>共 ${total} 台</span>${pages>1?`<nav aria-label="设备列表分页">
  <button class="button" data-page="previous" ${state.page?'':'disabled'}>上一页</button>
  <span>第 ${state.page+1} / ${pages} 页</span>
  <button class="button" data-page="next" ${state.page+1>=pages?'disabled':''}>下一页</button>
 </nav>`:''}</div>`;
}
function navigationReference(){const d=deviceById(state.drawer||state.selected);return {projectId:snapshot.projectId,revisionId:snapshot.revisionId,equipmentId:d?.id||'',equipmentName:d?.name||'',stationId:state.site,module:d?.module||state.view,mode:state.mode,screenId:locationReference?.screenId||preferredScreenId||'',screenName:locationReference?.screenName||''};}
function equipmentCategoryPicker(devices){
  if(state.view!=='monitoring')return '';
  return `<select class="filter-select" aria-label="筛选设备分类" data-change="equipment-category">
    <option value="all" ${state.equipmentCategory==='all'?'selected':''}>全部设备分类 · ${devices.length} 台</option>
    ${equipmentCategories.filter(id=>sectionForModule(id)===state.view).map(id=>`<option value="${id}" ${state.equipmentCategory===id?'selected':''}>${id==='water'?'泵阀设备':id==='general'?'未分类设备':MODULES[id].label} · ${devices.filter(device=>device.module===id).length} 台</option>`).join('')}
  </select>`;
}
function productionDeviceFilters(devices){
  const areas=state.view==='environment'?environmentGroupOptions(groupDevicesByLocation(devices),state.region)
    :[...new Set(devices.map(device=>device.room))].map(room=>`<option value="${esc(room)}" ${state.region===room?'selected':''}>${esc(room)}</option>`).join('');
  const types=state.view==='environment'?`<select class="filter-select" aria-label="筛选环境设备类型" data-change="environment-type">
    <option value="all" ${state.environmentType==='all'?'selected':''}>全部类型</option>
    ${environmentOverview(devices).types.map(type=>`<option value="${esc(type.id)}" ${state.environmentType===type.id?'selected':''}>${esc(type.label)} · ${type.total} 台</option>`).join('')}
  </select>`:'';
  return `<select class="filter-select" aria-label="筛选区域" data-change="region"><option value="all">全部区域</option>${areas}</select>${equipmentCategoryPicker(devices)}${types}`;
}
function productionDeviceSearch(){
  return `<label class="search">${icon('search')}<input type="search" aria-label="搜索辅控设备" data-input="device-search" value="${esc(state.search)}" placeholder="名称、编号或位置"></label>`;
}
function productionToolbar(){
  const devices=currentDevices(state.view),map=usesMapLayout();
  return `<div class="toolbar">
    <div class="tabs module-view-tabs" role="group" aria-label="设备视图">
      <button type="button" class="${map?'':'active'}" aria-pressed="${!map}" data-mode="cards">设备列表</button>
      <button type="button" class="${map&&!spatialView?'active':''}" aria-pressed="${map&&!spatialView}" data-mode="map">位置视图</button>
      ${spatialEnabled(state.view,state.modules[state.site])?spatialTab(state.view,spatialTabLabel(state.view)):''}
    </div>
    ${map?'':productionDeviceFilters(devices)}
    <label class="check-label"><input type="checkbox" data-change="abnormal" ${state.abnormal?'checked':''}>只看异常与未知</label>
    ${map?'':productionDeviceSearch()}
    <div class="toolbar-right">${map?`<span class="small muted">${devices.length} 台已配置设备</span>${!spatialView&&options.onOpenEngineering&&options.canEditPlacement?button('调整位置','placement','edit'):''}`:''}${button('刷新','refresh','refresh')}</div>
  </div>`;
}
function mapDirectoryHeader(focused,overview,count){
  const active=state.region!=='all'||state.search||state.view==='environment'&&state.environmentType!=='all'
    ||state.view==='monitoring'&&state.equipmentCategory!=='all';
  const title=focused?esc(focused.name):'设备目录';
  const total=focused&&count!==focused.equipmentIds.length?`${count} / ${focused.equipmentIds.length}`:count;
  const heading=`<div class="panel-head"><h2>${focused&&locationReference?.illustrated?icon('devices'):''}${title}</h2>
    <span class="small muted">${total} 台</span></div>`;
  if(overview||focused&&!active)return heading;
  return `${focused?heading:''}<details class="aux-map-directory-filters" data-dom-key="map-filters:${esc(state.view)}">
    <summary class="${focused?'':'panel-head'}">
      ${focused?'':`<h2>${title}<small class="small muted">${total} 台</small></h2>`}
      <span>模块筛选${active?' · 已启用':''}${icon('chevron')}</span>
    </summary>
    <div>${productionDeviceFilters(currentDevices(state.view))}${productionDeviceSearch()}</div>
  </details>`;
}
function readingHTML(row,device){return `<header class="drawer-point-heading"><h3 title="${esc(row.label)}">${esc(compactReadingLabel(device,row))}</h3><div class="reading-value">${esc(summaryReadingValue(row))}<span class="reading-unit">${esc(row.unit)}</span></div></header>`;}
function productionDeviceCard(d){return renderDeviceCard(d.card.type,d.card.sample,{asset,deviceId:d.id});}
function productionSelected(d){
 if(!d)return '';
 const view=locationDevicePresentation(d,{fieldLimit:6});
 return `<section class="panel map-selected-panel" data-dom-key="position-selected-device">
   <div class="panel-head"><h2>所选设备</h2>${!snapshot.preview?`<button type="button" class="link-button" data-show-in-list="${esc(d.id)}">设备列表 ${icon('arrow')}</button>`:''}${statusBadge(d)}</div>
   <div class="selected-device-body">
     <strong class="selected-device-title">${esc(deviceDisplayName(d))}</strong>
     <div class="selected-device-location" title="${esc(d.room)}">${esc(deviceLocationText(d))}</div>
     <div class="selected-device-fields">${view.fields.map(field=>`<div><span>${esc(field.label)}</span><strong>${esc(field.value)}</strong></div>`).join('')}</div>
     <div class="selected-device-meta">
       <div class="selected-device-quality"><span class="dot ${d.status==='offline'?'gray':''}"></span>${esc(d.statusLabel)}</div>
       <div class="selected-device-time" title="${esc(d.sourceTime)}">源时间 ${esc(view.sourceClock)}</div>
     </div>
     <button class="button" data-device="${esc(d.id)}">${icon('eye')}查看设备详情</button></div>
 </section>`;
}

function illustratedDeviceRow(device,selectedId){
  const view=locationDevicePresentation(device);
  const alarm=device.activeAlarm||device.card.sample.tone==='danger';
  const state=alarm?'alarm':device.status;
  const [value,...extra]=view.fields;
  const location=locationReference?.mappedFloor&&device.locationContext?.source==='directory'?device.locationContext.label:'';
  const secondary=location||(extra.length?extra.map(field=>field.label+' '+field.value).join(' · '):value?.label||view.location);
  const detail=alarm&&!device.statusLabel.includes('告警')?'告警 · '+device.statusLabel:device.statusLabel;
  return `<button type="button" class="aux-live-row" data-select-device="${esc(device.id)}" data-state="${esc(state)}"
    aria-pressed="${device.id===selectedId}" title="${esc(device.name+' · '+view.summary+' · '+detail)}">
    <span class="aux-live-symbol">${icon(view.icon)}</span>
    <span class="aux-live-name"><strong>${esc(deviceDisplayName(device))}</strong><small>${esc(secondary)}</small></span>
    <span class="aux-live-value"><strong>${esc(value?.value||'—')}</strong><small>${esc(detail)}</small></span>
  </button>`;
}
function productionLocationDirectory(ds,focused,selectedId){
  if(spatialView&&spatialView===state.view){
    if(ds.length)return ds.map(d=>illustratedDeviceRow(d,selectedId)).join('');
    return `<div class="empty">${currentDevices(state.view).length?'没有符合筛选条件的设备':'当前没有可查看的设备'}</div>`;
  }
  if(focused&&locationReference?.illustrated&&ds.length)return ds.map(d=>illustratedDeviceRow(d,selectedId)).join('');
  const item=d=>{const view=locationDevicePresentation(d);return `<button class="device-side-item ${selectedId===d.id?'selected':''}" data-select-device="${esc(d.id)}" aria-pressed="${selectedId===d.id}">${focused?icon(view.icon):''}<span class="device-side-copy"><strong>${esc(deviceDisplayName(d))}</strong><small title="${esc(d.room)}">${esc(view.location)} · ${esc(view.summary)}</small></span>${statusBadge(d)}</button>`;};
  if(focused)return ds.map(item).join('')||(focused.equipmentIds.length?'<div class="empty">没有符合筛选条件的设备</div>':'<div class="empty">当前范围内该房间没有关联设备</div>');
  if(!locationReference?.roomGroups?.length)return '';
  const sections=locationReference.roomGroups.map(room=>{
    const members=ds.filter(d=>room.equipmentIds.includes(d.id));if(!members.length)return '';
    const alerts=members.filter(d=>d.activeAlarm||d.card?.sample?.tone==='danger').length;
    return `<details class="aux-directory-room" data-dom-key="directory-room:${esc(locationReference.screenId)}:${esc(room.key)}" ${room.key===locationReference.roomKey||members.some(d=>d.id===state.selected)?'open':''}><summary>${esc(room.name)} <span>${members.length} 台${alerts?` · ${alerts} 告警`:''}</span></summary>${members.map(item).join('')}</details>`;
  });
  return sections.join('');
}
function overviewLocationDevices(){
 return currentDevices().filter(device=>state.overviewModule==='all'||(auxiliarySections.some(section=>section.id===state.overviewModule)
  ?sectionForDevice(device)===state.overviewModule:device.module===state.overviewModule));
}
function overviewLocationSidebar(){
 const ref=locationReference;
 if(!ref||state.homeDiagram||stationWorkspace.regionKey||state.overviewLayout!=='station'||state.overviewScope==='station'
   ||ref.overviewScope!==state.overviewScope||ref.stationId!==state.site||ref.projectId!==snapshot.projectId||ref.revisionId!==snapshot.revisionId)return '';
 const devices=overviewLocationDevices(),available=new Set(devices.map(device=>device.id));
 const rooms=ref.roomGroups||[],focused=rooms.find(room=>room.key===ref.roomKey);
 const allowed=new Set(rooms.flatMap(room=>room.equipmentIds));
 if(focused?.equipmentIds.length!==0&&!focused?.equipmentIds.some(id=>available.has(id))&&!(available.has(state.selected)&&allowed.has(state.selected)))return '';
 return productionLocationSidebar(devices.filter(device=>allowed.has(device.id)),true);
}
function productionLocationSidebar(ds,overview=false){
 const ids=new Map(ds.map(device=>[device.id,device]));
 const focused=locationReference?.roomGroups?.find(room=>room.key===locationReference.roomKey);
 if(!overview&&!focused&&!ids.has(state.selected))state.selected=null;
 const selectedId=focused&&locationReference.roomEntryFocus===locationFocus?null:state.selected;
 const scope=focused&&locationReference.illustrated?locationReference.directoryIds:focused?.equipmentIds;
 const selected=!scope||scope.includes(selectedId)||locationReference?.unplacedAlarmIds?.includes(selectedId)?ids.get(selectedId):null;
 const shown=focused?(locationReference.directoryIds||[]).map(id=>ids.get(id)).filter(Boolean):ds;
 return `<aside class="map-sidebar aux-position-sidebar${overview?' aux-overview-device-sidebar':''}" data-dom-key="position-sidebar" aria-label="位置图设备">
     ${productionSelected(selected)}
     <section class="panel map-device-panel${spatialView===state.view&&spatialView!=='overview'||focused&&locationReference?.illustrated?' aux-live-directory':''}" data-dom-key="position-device-directory">
       ${mapDirectoryHeader(focused,overview,shown.length)}
       <div data-aux-location-controls data-dom-key="map-directory-controls"></div>
       <div class="device-side-list" data-dom-key="location-directory:${focused?esc(focused.key):'floor'}">
         ${overview?'':'<div data-aux-location-alarms data-dom-key="location-alarms"></div>'}
         ${productionLocationDirectory(shown,focused,selectedId)}
         ${overview?'':'<div data-aux-unlocated-root data-dom-key="unlocated-equipment"></div>'}
       </div>
     </section>
   </aside>`;
}
function productionMap(){
 return `<div class="map-layout">
   <section class="panel map-canvas-panel">
     ${spatialView===state.view?spatialHost():`<div data-aux-location-root data-dom-key="location:${esc(state.site)}:${state.view}:${state.overviewScope}"></div>`}
   </section>
   ${productionLocationSidebar(allFiltered())}
 </div>`;
}
function historyLink(d){const row=d?.readings.find(row=>row.pointId);return row?`<button class="button" data-point-action="history" data-point-id="${esc(row.pointId)}" ${snapshot.preview?'disabled':''}>${icon('chart')}查看历史趋势</button>`:'';}
function productionDrawer(device){const d=snapshot.drawerDevices?.get(device.id)||device;const rows=d.readings.slice((state.slotPage||0)*32,(state.slotPage||0)*32+32);return `<section class="drawer" role="dialog" aria-modal="true" aria-labelledby="device-dialog-title"><div class="drawer-head"><span class="module-icon">${icon(d.icon)}</span><div><h2 id="device-dialog-title">${esc(deviceDisplayName(d))}</h2><p class="small muted">${esc(site().name)} / ${esc(deviceLocationText(d))}</p></div><button class="close" data-action="close" aria-label="关闭设备详情">${icon('close')}</button></div><div class="drawer-body"><div class="drawer-status">${statusBadge(d)}<span class="small muted">${d.readings.length} 个测点</span></div>${snapshot.drawerMessage?`<p class="notice offline-banner" role="status">${esc(snapshot.drawerMessage)}</p>`:''}${options.linkageRuntime&&!snapshot.preview?`<details class="v2-device-control"><summary>设备控制与原命令核查</summary><div data-aux-control-root data-dom-key="equipment-control:${esc(d.id)}"></div></details>`:''}${monitoringDetailHTML(d,{showRelated:!options.linkedMonitoring})}${d.specialized?`<div data-aux-events-root data-dom-key="equipment-events:${esc(d.id)}"></div>`:''}<div class="drawer-readings">${rows.map(row=>`<section class="drawer-point" data-dom-key="reading:${esc(row.slotId)}" aria-label="${esc(row.label)}">${readingHTML(row,d)}<div class="drawer-point-meta"><span>${esc(row.status)} · 原始质量 ${esc(row.quality)}</span><time title="${esc(row.sourceTime)}">${esc(compactPointTime(row.sourceTime))}</time></div><details class="drawer-point-source"><summary>采集来源与点值操作</summary><dl class="facts"><div><dt>质量</dt><dd>${esc(row.quality)}</dd></div><div><dt>源时间</dt><dd title="${esc(row.sourceTime)}">${esc(compactPointTime(row.sourceTime))}</dd></div><div><dt>接收时间</dt><dd title="${esc(row.receivedTime)}">${esc(compactPointTime(row.receivedTime))}</dd></div><div><dt>逻辑点 ID</dt><dd>${esc(row.pointId||'待绑定')}</dd></div><div><dt>采集节点</dt><dd>${esc(row.nodeId||'待同步')}</dd></div></dl><div class="drawer-actions"><button class="button" data-point-action="value" data-point-id="${esc(row.pointId)}" ${snapshot.preview||!row.pointId?'disabled':''}>点值详情</button><button class="button" data-point-action="history" data-point-id="${esc(row.pointId)}" ${snapshot.preview||!row.pointId?'disabled':''}>历史趋势</button>${options.onOpenDiagnostics?`<button class="button" data-point-action="diagnostics" data-point-id="${esc(row.pointId)}" ${snapshot.preview||!row.pointId?'disabled':''}>来源诊断</button>`:''}</div></details></section>`).join('')||'<p class="muted">尚未配置测点槽</p>'}</div>${d.readings.length>32?`<div class="drawer-actions"><button class="button" data-slots="previous" ${state.slotPage?'':'disabled'}>上一页测点</button><span>第 ${(state.slotPage||0)+1} 页</span><button class="button" data-slots="next" ${((state.slotPage||0)+1)*32>=d.readings.length?'disabled':''}>下一页测点</button></div>`:''}<details><summary>设备属性与稳定身份</summary><dl class="facts"><div><dt>设备编号</dt><dd>${esc(d.code)}</dd></div><div><dt>设备说明</dt><dd>${esc(d.description)}</dd></div><div><dt>原始设备名</dt><dd>${esc(d.name)}</dd></div>${d.attributes.map(attribute=>`<div><dt>${esc(attribute.name)}</dt><dd>${esc(attribute.value)} ${esc(attribute.unit)}</dd></div>`).join('')}<div><dt>稳定设备 ID</dt><dd>${esc(d.id)}</dd></div><div><dt>${snapshot.preview?'草稿修订':'已发布修订'}</dt><dd>${esc(snapshot.revisionId)}</dd></div></dl></details><div class="drawer-actions">${button('在位置图中查看','locate-detail','pin')}${button('查看告警中心','alarms-detail','alarm')}${options.onOpenEngineering?button('配置当前设备','configure-device','gear')+(options.canEditPlacement?button('调整设备位置','placement','pin'):''):''}</div></div></section>`;}
function openProductionDevice(id,{linked=false,returnTo=null,linkedPage=0,intent=null}={}){const d=deviceById(id);if(!d)return;controlIntent=intent;sceneReference=null;linkedPoints=null;state.linkedRequest=++linkedRequestSerial;state.linkedOpen=linked;state.linkedPage=linkedPage;state.linkedReturn=returnTo;state.drawer=id;state.selected=id;locationFocus++;state.slotPage=0;render();openOverlay(productionDrawer(d));connectRendered();}
function compactReadingLabel(device,row){
 return compactSignalLabel(device.name,row.label);
}
function summaryReadingValue(row){
 const raw=String(row.value);
 if(row.valueKind==='singlePoint')return row.current?({'true':'是','false':'否'}[raw]||raw):'未知';
 if(!row.analog||!/^[-]?\d+\.\d+$/.test(raw))return raw;
 const number=Number(raw);
 return Number.isFinite(number)&&Math.abs(number)<1e12?number.toFixed(2).replace(/\.?0+$/,''):raw;
}
function summaryReadingUnit(row){return row.analog&&['C','°C'].includes(row.unit)?'℃':row.unit;}
function productionEnvironmentFacts(){return renderEnvironmentOverview(environmentOverview(currentDevices('environment'),{alarmReady:snapshot.alarmReady&&!snapshot.alarmUncertain&&!snapshot.preview}),icon);}
function productionSummaryAlert(module){const list=currentDevices(module),d=list.find(d=>d.status==='danger')||list.find(d=>d.status==='warning')||list[0],role=d?.card.type.roles.find(r=>r.required),value=role?d.card.sample.values[role.id]:null,signal=d?.card.sample.unknown?'当前状态未知':typeof value==='boolean'?(value?role.on:role.off):d?.statusLabel;return d?`<button class="summary-alert" data-device="${esc(d.id)}"><span class="dot ${d.status==='offline'?'gray':d.status==='danger'?'red':d.status==='warning'?'amber':''}"></span><span>${esc(deviceDisplayName(d))}<small>${esc(signal)} · ${esc(d.statusLabel)}</small></span>${icon('arrow')}</button>`:'';}
function productionMonitor(){return `<div class="aux-summary-cards">${overviewPriority(currentDevices('monitoring')).slice(0,4).map(d=>`<div class="compact aux-runtime-compact">${productionDeviceCard(d)}</div>`).join('')||'<p class="empty">尚未配置在线监测设备</p>'}</div>`;}
function productionUtilities(modules){modules=modules.filter(module=>currentDevices(module).length);return modules.some(m=>['lighting','water','power'].includes(m))?`<section class="panel compact-panel station-utilities-panel"><div class="utility-grid">${modules.filter(m=>['lighting','water','power'].includes(m)).map(m=>{const ds=currentDevices(m);return `<button class="utility-summary" data-view="${m}"><span class="utility-title">${icon(MODULES[m].icon)}${MODULES[m].label}${icon('arrow')}</span><span class="utility-main"><b>${ds.length}</b><small>配置设备</small></span><span class="utility-meta">${ds.filter(d=>d.status==='offline').length} 台数据未知</span></button>`;}).join('')}</div></section>`:'';}
function productionInsight(list){const d=list.find(d=>d.status==='danger')||list.find(d=>d.status==='warning')||list[0];return d?`<div class="module-insight"><span>${esc(deviceDisplayName(d))}</span><strong>${esc(moduleListSignal(d))} · ${esc(d.statusLabel)}</strong></div>`:'';}
function openRuntimeTools(){
 if(snapshot.preview)return;
 const actions=options.onOpenOpsView?[
  {view:'realtime',label:'实时数据',symbol:'chart'},
  {view:'alarms',label:'告警',symbol:'alarm'},
  {view:'reports',label:'运行报表',symbol:'list'},
 ]:[];
 actions.push(...homeMenuGroups().flatMap(group=>group.items));
 if(!actions.length)return;
 modal('后台菜单',`<div class="aux-runtime-tools">${actions.map(({view,action,label,symbol})=>`<button type="button" class="aux-runtime-tool" ${view?`data-ops-view="${view}"`:`data-action="${action}"`}>
  <span class="aux-runtime-tool-icon" aria-hidden="true">${icon(symbol)}</span>
  <span>${label}</span>${icon('arrow','aux-runtime-tool-arrow')}
 </button>`).join('')}</div>`);
}
function handleProductionAction(action){if(action==='alarm-records'){openSharedAlarms();return true;}if(action==='home-menu'){openHomeMenu();return true;}if(action==='toggle-professional'){state.professionalOpen=!state.professionalOpen;render();return true;}if(action==='clear-professional'){changeProfessional(emptyProfessionalFilters());return true;}if(action==='toggle-topology'){state.topologyOpen=!state.topologyOpen;render();return true;}if(action==='clear-topology'){changeTopology(emptyTopologyFilters());return true;}if(action==='configure-device'){options.onOpenEngineering?.({...navigationReference(),target:'equipment'});return true;}if(action==='fit'){locationFit++;render();return true;}if(action==='refresh'){if($('#overlay').childElementCount)closeOverlay();locationReload++;render();options.onRefresh?.();return true;}if(action==='project-picker'){modal('工程与画面',`${Object.keys(SITES).length>1?`<label class="field">站点<select data-change="site" aria-label="辅控站点">${Object.entries(SITES).map(([id,site])=>`<option value="${esc(id)}" ${id===state.site?'selected':''}>${esc(site.name)}</option>`).join('')}</select></label>`:''}${options.hasProjectPicker?'<div data-aux-project-picker></div>':''}`);options.onRendered?.(root,production?locationContext():undefined);return true;}if(action==='account'){modal('当前账户',`<div class="config-rows"><button class="config-row" data-action="workspaces">${icon('home')}工作区</button><button class="config-row" data-action="password">${icon('gear')}修改密码</button><button class="config-row" data-action="logout">${icon('arrow')}退出登录</button></div>`);return true;}const callbacks={diagnostics:options.onOpenDiagnostics,workspaces:options.onOpenWorkspaces,password:options.onOpenPassword,logout:options.onLogout};if(Object.hasOwn(callbacks,action)){closeOverlay();callbacks[action]?.();return true;}return false;}
function spatialPointIds(devices){
 const anchors=spatialView==='overview'&&siteDevices?.station===state.site?siteDevices.ids:null;
 const linked=devices.filter(device=>(anchors?anchors.has(device.id):device.spatialInstanceId||sceneModel(device))&&state.modules[state.site].includes(device.module));
 // Keep the active roles of every visible instance ahead of optional detail slots.
 const roles=linked.flatMap(device=>device.card.type.roles.map(role=>role.pointId).filter(Boolean));
 return [...new Set([...roles,...auxiliaryPointIds(linked)])];
}
function homeRealtimePointIds(devices,locationVisible){
 const {birdseye,selectedArea,showControls}=homeRealtimeView;
 const byId=new Map(devices.map(device=>[device.id,device]));
 const shortcutIds=showControls?homePanels.flatMap(type=>{
  const key=equipmentKey(type);
  return [equipmentControl.selected[key],...(equipmentControl.shortcuts[key]||[])];
 }):[];
 const shortcuts=shortcutIds.map(id=>byId.get(id)).filter(Boolean);
 const focused=[locationVisible?state.selected:null,selectedArea?stationWorkspace.birdseyeEquipmentId:null]
  .map(id=>byId.get(id)).filter(Boolean);
 const rolePoints=members=>members.flatMap(device=>(device.card?.type?.roles||[]).map(role=>role.pointId).filter(Boolean));
 const lighting=showControls&&homePanels.includes('light')?devices.filter(device=>device.type==='light'):[];
 return [...new Set([
  ...rolePoints(shortcuts),
  ...auxiliaryPointIds([...shortcuts,...focused],{drawer:true}),
  ...(spatialView==='overview'&&!locationVisible?spatialPointIds(overviewLocationDevices()):[]),
  ...(locationVisible?locationPoints:[]),
  ...stationBirdseyeRealtimePoints(birdseye),
  ...auxiliaryPointIds(selectedArea?.members||[],{drawer:true}),
  ...rolePoints(lighting),
 ])].slice(0,auxiliaryHomeRealtimeBudget).sort();
}
function reportVisiblePoints(){
 if(!production)return;
 const home=state.view==='overview',drawer=state.drawer&&deviceById(state.drawer);
 const locationVisible=(home&&state.overviewScope!=='station'||!drawer&&state.mode==='map'&&isModuleView())
  &&(!topologyEnabled(state.view)||topologyModel().valid&&topologyModel().matches.length>0)
  &&(state.view!=='water'||professionalModel().valid&&professionalModel().matches.length>0);
 const linked=drawer&&linkedPoints?.equipmentId===drawer.id&&linkedPoints.request===state.linkedRequest
  &&linkedPoints.scopeKey===linkContext(drawer.id).key?linkedPoints.pointIds:[];
 const drawerIds=drawer?[...new Set([...auxiliaryPointIds([drawer],{drawer:true,slotPage:state.slotPage}),...linked])].sort():[];
 const devices=home?currentDevices():state.mode==='map'?allFiltered():deviceListPage().devices;
 const listPoints=!home&&isModuleView()&&state.mode==='cards'?deviceListLivePoints():null;
 const devicePoints=listPoints??auxiliaryPointIds(devices);
 const stationSummary=home&&devicePoints.length>auxiliaryPointBudget;
 const ids=[...new Set([
  ...devicePoints,...(locationVisible&&!stationSummary?locationPoints:[]),...moduleSupplementaryPoints(),
 ])].sort();
 const priorityIds=ids.length<=auxiliaryPointBudget?[]:home?homeRealtimePointIds(devices,locationVisible):
  spatialView===state.view?spatialPointIds(devices).slice(0,auxiliaryHomeRealtimeBudget).sort():[];
 const key=JSON.stringify([ids,priorityIds,home]);
 if(key!==lastPointIds){lastPointIds=key;options.onVisiblePoints?.(ids,priorityIds,home);}
 let detail=drawerIds;
 if(detail.length){
  const shared=new Set(ids.length<=auxiliaryPointBudget?ids:priorityIds);
  detail=detail.filter(id=>!shared.has(id));
 }
 const detailKey=JSON.stringify(detail);
 if(detailKey!==lastDrawerPointIds){lastDrawerPointIds=detailKey;options.onDrawerPoints?.(detail);}
}
function changeProfessional(filters){state.professional=filters;state.page=0;state.selected=null;locationPoints=[];locationFocus++;render();}
listen(root,'change',event=>{const field=event.target.dataset.professionalField;if(!production||state.view!=='water'||!['profile','role','signalState'].includes(field))return;const filters={...state.professional,[field]:event.target.value};if(field==='profile'){filters.role='';filters.signalState='unknown';}if(field==='role')filters.signalState='unknown';changeProfessional(filters);});
listen(root,'click',event=>{const button=event.target.closest('[data-professional-role]');if(production&&state.view==='water'&&button)changeProfessional({...state.professional,role:button.dataset.professionalRole,signalState:button.dataset.professionalState});});
function changeTopology(filters){state.topology=filters;state.page=0;state.selected=null;locationPoints=[];locationFocus++;render();}
listen(root,'change',event=>{const field=event.target.dataset.topologyField;if(!production||!['controller','circuit','zone','role','signalState'].includes(field))return;const filters={...state.topology,[field]:event.target.value};if(field==='controller')filters.circuit='';changeTopology(filters);});
listen(root,'click',event=>{const button=event.target.closest('[data-topology-role]');if(production&&button)changeTopology({...state.topology,role:button.dataset.topologyRole,signalState:button.dataset.topologyState});});
function locationContext(){const ds=state.view==='overview'?overviewLocationDevices():allFiltered();return {siteTarget,spatialOverview:spatialView==='overview',equipmentIds:ds.map(d=>d.id),stationId:state.site,module:state.view,overviewScope:state.overviewScope,preferredScreenId,followScreenId:followedFloor?.focus===locationFocus?followedFloor.screenId:'',selectedEquipmentId:state.selected||'',drawerEquipmentId:state.drawer||'',controlIntent,sceneReference,homeControlBusy:!!homeControlStatus.busy,lightingEquipmentIds:controlDevices('light').map(device=>device.id),drawerLinkedRequest:state.linkedRequest,drawerLinkedOpen:state.linkedOpen,drawerLinkedPage:state.linkedPage,drawerReturnEquipmentId:state.linkedReturn?.id||'',focus:locationFocus,fit:locationFit,reload:locationReload};}
listen(root,'click',event=>{const button=event.target.closest('[data-linked-monitoring]');if(production&&options.linkedMonitoring&&button&&linkContext(button.dataset.linkedMonitoring).items.length)openProductionDevice(button.dataset.linkedMonitoring,{linked:true});});
function connectRendered(){rememberMonitor();reportVisiblePoints();options.onRendered?.(root,production?locationContext():undefined);}
function applySnapshot(next,redraw){
 next=v2Snapshot(next);
 const layout=next.message!==snapshot.message||next.alarmReady!==snapshot.alarmReady,previousView=state.view,previousSite=state.site,previousProject=snapshot.projectId,previousRevision=snapshot.revisionId;
 snapshot=next;SITES=next.sites;DEVICES=next.devices;ALARMS=next.alarms;
 state.modules=Object.fromEntries(Object.entries(SITES).map(([id,site])=>[id,[...site.modules]]));
 for(const id of Object.keys(SITES))state.projectThemes[id]||='light';
 if(!Object.hasOwn(SITES,state.site)){state.site=Object.keys(SITES)[0];state.drawer=null;state.selected=null;}
 if(!['overview',...auxiliarySections.map(section=>section.id)].includes(state.view)){state.view='overview';state.homeDiagram=null;}
 if(spatialView&&spatialView!=='overview'&&!spatialEnabled(spatialView,state.modules[state.site])){
  spatialView='';state.mode='cards';state.selected=null;
 }
 if(previousSite!==state.site||previousProject!==next.projectId||previousRevision!==next.revisionId){state.homeDiagram=null;preferredScreenId='';moduleScreenId='';followedFloor=null;if(previousProject!==next.projectId||previousRevision!==next.revisionId)locationCatalog=[];}
 if(state.equipmentCategory!=='all'&&!state.modules[state.site].includes(state.equipmentCategory))state.equipmentCategory='all';
 if(state.environmentType!=='all'&&!environmentOverview(currentDevices('environment')).types.some(type=>type.id===state.environmentType))state.environmentType='all';
 if(!redraw)return;
 render(layout||previousView!==state.view||previousSite!==state.site);
 if(state.drawer){const device=deviceById(state.drawer);if(device)writeHTML($('#overlay'),`<div class="overlay-backdrop" data-action="close"></div>${productionDrawer(device)}`,true);else closeOverlay();}
}
listen(root,'change',event=>{if(!production)return;if(event.target.dataset.change==='equipment-category'){const value=event.target.value;if(value==='all'||equipmentCategories.includes(value)){state.equipmentCategory=value;changeProfessional(emptyProfessionalFilters());}return;}if(event.target.dataset.change!=='environment-type')return;const value=event.target.value;if(value==='all'||environmentOverview(currentDevices('environment')).types.some(type=>type.id===value)){state.environmentType=value;state.page=0;state.selected=null;render();}});
listen(root,'click',event=>{if(!production)return;const button=event.target.closest('[data-open-environment-type]');if(!button||button.disabled)return;const type=button.dataset.openEnvironmentType;if(type==='all'||environmentOverview(currentDevices('environment')).types.some(item=>item.id===type))setView('environment',undefined,{environmentType:type,mode:'cards'});});
listen(root,'click',event=>{if(!production)return;const el=event.target.closest('[data-page],[data-slots],[data-point-action],[data-ops-view]');if(!el||el.disabled)return;if(el.dataset.opsView){closeOverlay();options.onOpenOpsView?.(el.dataset.opsView);}else if(el.dataset.pointAction){const reference={...navigationReference(),pointId:el.dataset.pointId,history:el.dataset.pointAction==='history'};if(el.dataset.pointAction==='diagnostics')options.onOpenDiagnostics?.(reference);else options.onOpenPoint?.(reference);}else if(el.dataset.slots){state.slotPage=Math.max(0,(state.slotPage||0)+(el.dataset.slots==='next'?1:-1));writeHTML($('#overlay'),`<div class="overlay-backdrop" data-action="close"></div>${productionDrawer(deviceById(state.drawer))}`,true);connectRendered();}else{state.page=Math.max(0,state.page+(el.dataset.page==='next'?1:-1));render();listViewport?.scrollTo({top:0});}});
let composingSearch=false;
function filterDevices(input){state.search=input.value;state.page=0;render();}
listen(root,'click',event=>{
 const button=event.target.closest('[data-statistics-dimension],[data-statistics-page]');
 if(!button||button.disabled)return;
 if(button.dataset.statisticsDimension){
  deviceStatistics.dimension=button.dataset.statisticsDimension;
  deviceStatistics.page=0;
 }else deviceStatistics.page+=button.dataset.statisticsPage==='next'?1:-1;
 render(false);
});
listen(root,'compositionstart',event=>{if(event.target.dataset.input==='device-search')composingSearch=true;});
listen(root,'compositionend',event=>{if(event.target.dataset.input!=='device-search')return;composingSearch=false;filterDevices(event.target);});
listen(root,'input',event=>{if(!production||event.target.dataset.input!=='device-search'||event.isComposing||composingSearch)return;filterDevices(event.target);});

function isOnHome(stationId){return !disposed&&!snapshot.preview&&!sceneReference&&state.view==='overview'&&state.site===stationId;}
listen(root,'click',event=>{
 const target=event.target.closest('[data-verify-home-control]');
 if(target&&!target.disabled)void options.homeControls?.lookup(state.site,target.dataset.verifyHomeControl);
});
listen(root,'click',event=>{
 const target=event.target.closest('[data-device-control],[data-lighting-shortcut],[data-equipment-picker],[data-control-list],[data-control-mode],[data-equipment-run],[data-equipment-adjust]');
 if(!target||target.disabled)return;
 const id=target.dataset.deviceControl||target.dataset.lightingShortcut||target.dataset.controlMode||target.dataset.equipmentRun||target.dataset.equipmentAdjust;
 if(id){
  const device=deviceById(id);if(!device)return;
  const action=target.dataset.controlAction||auxiliaryControlAction(device.type,target.dataset.equipmentAdjust?'adjust':target.dataset.runValue);
  const label=target.dataset.controlLabel||target.getAttribute('aria-label')||target.textContent.trim();
  const intent=action?{requestId:++controlIntentSerial,projectId:snapshot.projectId,revisionId:snapshot.revisionId,equipmentId:id,action,label}:null;
  const homeSwitch=target.classList.contains('v2-light-toggle')||target.hasAttribute('data-equipment-run')&&['air','fan'].includes(device.type);
  if(intent&&homeSwitch&&target.closest('.aux-home-controls')&&options.homeControls){
   if(isOnHome(state.site)&&effectiveStatus(device)==='normal')void options.homeControls.device({...intent,stationId:state.site,label:device.type==='light'?`${deviceDisplayName(device)} ${label}`:label});
   return;
  }
  openProductionDevice(id,{intent});const panel=root.querySelector('.v2-device-control');if(panel){panel.open=true;panel.scrollIntoView?.({block:'nearest'});}return;
 }
 const type=target.dataset.equipmentPicker||target.dataset.controlList;
 const devices=type==='light'?currentDevices().filter(device=>device.type==='light'||device.module==='lighting'):controlDevices(type);modal('设备目录',`<div class="device-side-list">${devices.map(device=>`<button class="side-device" data-device="${esc(device.id)}"><strong>${esc(device.name)}</strong><span>${esc(device.room)}</span>${statusBadge(device)}</button>`).join('')||'<p class="empty">尚未配置设备</p>'}</div>`);
});
listen(root,'click',event=>{
 const target=event.target.closest('[data-configure-control]');if(!target||!production||!options.onOpenEngineering||!HOME_PANELS.some(panel=>panel.type===target.dataset.configureControl))return;
 const device=target.dataset.equipmentId?deviceById(target.dataset.equipmentId):null;if(target.dataset.equipmentId&&!device)return;
 options.onOpenEngineering({projectId:snapshot.projectId,revisionId:snapshot.revisionId,stationId:state.site,equipmentId:device?.id||'',module:target.dataset.configureControl==='light'?'lighting':'environment',target:'equipment'});
});
listen(root,'click',event=>{const target=event.target.closest('[data-equipment-tab],[data-equipment-select]');if(!target)return;if(target.dataset.equipmentTab)selectEquipmentType(target.dataset.equipmentTab);else {const device=deviceById(target.dataset.equipmentSelect);if(device){equipmentControl.selected[equipmentKey(device.type)]=device.id;render();}}});

listen(root,'click',event=>{
 const target=event.target.closest('[data-incident],[data-incident-device],[data-incident-position],[data-region-control],[data-region-device]');if(!target||target.disabled)return;
 const alarm=currentAlarms().find(alarm=>alarm.id===(target.dataset.incident||target.dataset.incidentPosition));
 const id=target.dataset.incidentDevice||target.dataset.regionControl||target.dataset.regionDevice||alarm?.device;
 if(id)openDevice(id);
});

listen(root,'click',event=>{
 const target=event.target.closest('[data-alarm-location]');
 if(!target||!snapshot.alarmReady||snapshot.preview)return;
 const alarm=currentAlarms().find(item=>item.id===target.dataset.alarmLocation);
 if(alarm?.record)options.onLocateAlarm?.(alarm.record);
});

return {update:next=>applySnapshot(next,true),openDevice,isOnHome,leaveSpatial,
canShowNewAlarm(){return !disposed&&!snapshot.preview&&!document.hidden&&state.view==='overview'&&
 !state.homeDiagram&&state.overviewScope==='station'&&!stationWorkspace.regionKey&&!homeControlStatus.busy&&
 !$('#overlay').childElementCount&&!document.querySelector('dialog[open]')&&!root.querySelector('details[open], input:focus, select:focus, textarea:focus');},
chooseOverviewFloor(id,equipmentId){
 if(!snapshot.preview&&state.view==='overview'&&overviewLocations.some(entry=>entry.id===id&&!entry.disabled&&
  (!equipmentId||entry.equipmentIds.includes(equipmentId))))selectOverviewScope(id,null,equipmentId);
},
previewStationDevice(id){
 const d=overviewLocationDevices().find(d=>d.id===id);
 if(snapshot.preview||state.view!=='overview'||spatialView!=='overview'||!d||!state.modules[state.site].includes(d.module))return;
 if(!sceneModel(d)&&!d.spatialInstanceId){showDeviceList(id);return;}
 state.topology=emptyTopologyFilters();state.professional=emptyProfessionalFilters();
 setView(d.module,id,{mode:'map',spatial:sectionForDevice(d)});
},
setSiteDevices(station,ids){
 if(disposed||state.site!==station&&ids)return;
 if(!ids&&siteDevices?.station!==station)return;
 siteDevices=ids?{station,ids:new Set(ids)}:null;
 reportVisiblePoints();
},
openSiteDevice(id){
 if(snapshot.preview||spatialView!=='overview'||state.site!==siteDevices?.station||!siteDevices.ids.has(id))return;
 if(overviewLocationDevices().some(d=>d.id===id&&state.modules[state.site].includes(d.module)))openProductionDevice(id);
},
openSpatialDevice(id){
 const device=DEVICES.find(item=>item.id===id&&(item.spatialInstanceId||sceneModel(item)));
 if(!device||snapshot.preview||!SITES[device.stationId]?.modules.includes(device.module))return;
 const kind=sectionForDevice(device);
 if(!spatialEnabled(kind,SITES[device.stationId].modules))return;
 state.site=device.stationId;
 state.topology=emptyTopologyFilters();state.professional=emptyProfessionalFilters();
 setView(kind,id,{mode:'map',spatial:kind});
},
openAlarmDevice(id,screenId){
 const device=DEVICES.find(item=>item.id===id&&SITES[item.stationId]?.modules.includes(item.module));
 if(!device||snapshot.preview)return;
 state.site=device.stationId;
 state.topology=emptyTopologyFilters();state.professional=emptyProfessionalFilters();
 setView(device.module,id,{mode:screenId?'map':'cards',screenId:screenId||''});
 openProductionDevice(id);
},
setHomeControlStatus(result){if(!disposed){homeControlStatus=result;render(false);}},
runHomeLightingBatch(request){if(isOnHome(state.site))void options.homeControls?.lightingBatch({...request,stationId:state.site,equipmentIds:controlDevices('light').map(device=>device.id)});},
openScene(reference){if(snapshot.preview||homeControlStatus.busy||!options.linkageRuntime||reference?.projectId!==snapshot.projectId||reference.revisionId!==snapshot.revisionId||!reference.sceneId)return;controlIntent=null;sceneReference={...reference};state.drawer=null;modal('照明场景与原命令核查','<div data-aux-linkage-root></div>');connectRendered();},
setModuleLocationSelection(selection){
 if(selection?.projectId!==snapshot.projectId||selection.revisionId!==snapshot.revisionId||selection.stationId!==state.site||selection.module!==state.view||selection.focus!==locationFocus||!usesMapLayout())return;
 moduleScreenId=selection.screenId;
},
openRelatedDevice(id,page=0){if(!state.drawer||!linkContext(state.drawer).items.some(item=>item.id===id&&item.device))return;openProductionDevice(id,{returnTo:{id:state.drawer,page}});},
returnFromRelated(){const reference=state.linkedReturn;if(!reference||!linkContext(reference.id).items.some(item=>item.id===state.drawer&&item.device))return;openProductionDevice(reference.id,{linked:true,linkedPage:reference.page});},
setLocationCatalog(catalog){if(!catalog||catalog.projectId!==snapshot.projectId||catalog.revisionId!==snapshot.revisionId||!Array.isArray(catalog.entries))return;if(catalogStatus===catalog.status&&JSON.stringify(integratedStations)===JSON.stringify(catalog.integrated||[])&&JSON.stringify(locationCatalog)===JSON.stringify(catalog.entries))return;
 catalogStatus=catalog.status;locationCatalog=catalog.entries;
 integratedStations=catalog.integrated||[];
 if(preferStation3D()&&state.view==='overview'&&!state.homeDiagram&&state.overviewScope==='station'&&!stationWorkspace.regionKey){
  spatialView='overview';state.overviewLayout='station';
 }
 if(pendingLocation&&catalogStatus!=='loading'&&state.mode==='cards'){
  const id=pendingLocation;pendingLocation='';locateListedDevice(id);
 }else render();},
setLinkedPoints(reference){if(!reference||!Array.isArray(reference.pointIds)||!Number.isInteger(reference.page)||reference.page<0)return;if(reference.projectId!==snapshot.projectId||reference.revisionId!==snapshot.revisionId||reference.equipmentId!==state.drawer||reference.request!==state.linkedRequest||reference.scopeKey!==linkContext(state.drawer).key||snapshot.preview&&reference.pointIds.length)return;const scope=linkContext(state.drawer),allowed=new Set(monitoringLinkPointIds(scope,reference.page,{open:true}));if(reference.page!==monitoringLinkPage(scope,reference.page).number||new Set(reference.pointIds).size!==reference.pointIds.length||reference.pointIds.some(id=>!allowed.has(id)))return;linkedPoints=reference;reportVisiblePoints();},setOverviewLocations(choices){if(JSON.stringify(overviewLocations)===JSON.stringify(choices))return;overviewLocations=choices;if(state.overviewScope!=='station'&&choices.length&&!choices.some(item=>item.id===state.overviewScope&&!item.disabled))state.overviewScope=choices.find(item=>!item.disabled)?.id||'station';render();},setLocationAvailability(reference){if(reference?.projectId!==snapshot.projectId||reference.revisionId!==snapshot.revisionId||reference.stationId!==state.site||reference.module!==state.view||reference.focus!==locationFocus||JSON.stringify(reference.equipmentIds)!==JSON.stringify(allFiltered().map(d=>d.id)))return;if(reference.empty&&usesMapLayout()&&!locationModeExplicit){state.mode='cards';state.page=0;render();}},setLocationReference(reference){
 if(reference&&(reference.projectId!==snapshot.projectId||reference.revisionId!==snapshot.revisionId||reference.stationId!==state.site
   ||(reference.overviewScope?(state.view!=='overview'||reference.overviewScope!==state.overviewScope):!usesMapLayout())))return;
 const before=JSON.stringify(locationReference);
 locationReference=reference;
 if(before!==JSON.stringify(locationReference))render();
},
restoreReference(reference){
 if(reference?.projectId!==snapshot.projectId)return;
 spatialView='';
 const d=DEVICES.find(d=>d.id===reference.equipmentId);
 if(reference.target==='placement'&&reference.fromMap){
  if(!SITES[reference.stationId])return;
  state.site=reference.stationId;
  setView(reference.module,d?.stationId===state.site?d.id:undefined,{mode:'map',screenId:reference.screenId});
  return;
 }
 if(d){state.site=d.stationId;state.topology=emptyTopologyFilters();state.professional=emptyProfessionalFilters();locationPoints=[];state.view=sectionForDevice(d);state.equipmentCategory=state.view==='monitoring'&&equipmentCategories.includes(d.module)?d.module:'all';state.mode=reference.mode==='map'?'map':'cards';state.selected=d.id;preferredScreenId=reference.screenId||'';moduleScreenId=preferredScreenId;followedFloor=null;render();openDevice(d.id);}},selectLocationDevice,destroy(){disposed=true;siteLookup?.abort();const host=root.getRootNode()?.host;if(host)delete host.dataset.homeOverview;if(fitFrame!==null)window.cancelAnimationFrame(fitFrame);clearTimeout(notify.timer);for(const release of cleanup.reverse())release();if(isNativeFullscreen())void document.exitFullscreen?.();root.replaceChildren();},setLocationPoints(ids){locationPoints=ids;reportVisiblePoints();}};
}
