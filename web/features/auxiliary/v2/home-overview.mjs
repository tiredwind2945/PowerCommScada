import {auxiliarySections,sectionDevices} from './navigation.mjs';
import {overviewInventory} from '../overview-v2.mjs';
import {homeDiagramKinds} from './home-diagrams.mjs';

// Layout follows powercommassets/auxiliary-control-center. Data and routes remain owned here.
export const homeSystemDefinitions=Object.freeze(auxiliarySections.map(section=>Object.freeze({...section,description:section.desc})));

export function homeSystems(devices,snapshot,enabledModules){
 return homeSystemDefinitions.map(definition=>{
  const members=definition.deferred?[]:sectionDevices(devices,definition.id,enabledModules);
  const inventory=overviewInventory(members,snapshot);
  const abnormal=members.filter(device=>device.activeAlarm||['warning','danger'].includes(device.status)).length;
  const tone=definition.deferred||!inventory.total?'empty':!inventory.alarmsKnown?'unknown':abnormal?'warning':inventory.unknown?'unknown':'normal';
  const status=definition.deferred?'尚未接入':!inventory.total?'尚未配置':!inventory.alarmsKnown?'告警待同步':abnormal?`${abnormal} 台异常`:inventory.unknown?`${inventory.unknown} 台数据未知`:'数据可用';
  return {...definition,...inventory,abnormal:inventory.alarmsKnown?abnormal:null,tone,status};
 });
}

export function renderHomeNavigation({systems,query,expandedId=null,locationExpandedId=null,locationsBySystem={},diagram=null,esc,icon}){
 const search=query.trim().toLocaleLowerCase(),matchesSystem=system=>(system.label+system.description).toLocaleLowerCase().includes(search);
 const matchesLocation=location=>location.label.toLocaleLowerCase().includes(search);
 const matchesLocationBranch=system=>'位置视图平面图'.includes(search)||(locationsBySystem[system.id]||[]).some(matchesLocation);
 const filtered=systems.filter(system=>matchesSystem(system)||homeDiagramKinds.some(kind=>kind.label.includes(search))||matchesLocationBranch(system));
 const openId=expandedId===''?null:filtered.some(system=>system.id===expandedId)?expandedId:search?filtered[0]?.id:null;
 const image=system=>`<span class="aux-home-system-icon">${icon(system.icon)}</span>`;
 return `<aside class="panel aux-home-navigation" aria-label="主页子系统导航"><div class="aux-home-panel-heading"><h2>子系统导航</h2><span>${systems.length} 项</span></div><label class="aux-home-search"><span>${icon('search')}</span><input type="search" data-home-search aria-label="搜索主页子系统" placeholder="搜索子系统或图纸" value="${esc(query)}">${query?'<button type="button" class="link-button" data-home-clear aria-label="清空子系统搜索">清空</button>':''}</label><nav aria-label="主页业务入口"><button type="button" class="aux-home-nav-overview" data-view="overview" ${diagram?'':'aria-current="page"'}>${icon('home')}<strong>全站总览</strong></button>${filtered.map(system=>{
  const open=system.id===openId,children=matchesSystem(system)?homeDiagramKinds:homeDiagramKinds.filter(kind=>kind.label.includes(search));
  const locations=locationsBySystem[system.id]||[],shownLocations=matchesSystem(system)||'位置视图平面图'.includes(search)?locations:locations.filter(matchesLocation);
  const locationOpen=locationExpandedId===system.id||locationExpandedId===null&&!!search&&matchesLocationBranch(system);
  const locationId=`aux-home-locations-${system.id}`;
  const locationHTML=matchesSystem(system)||matchesLocationBranch(system)?`<div class="aux-home-location-branch"><div class="aux-home-location-row">${locations.length?`<button type="button" class="aux-home-location-toggle" data-home-location-expand="${esc(system.id)}" aria-label="${locationOpen?'收起':'展开'}${esc(system.label)}位置视图" aria-expanded="${locationOpen}" aria-controls="${esc(locationId)}">${icon('arrow')}</button>`:''}<button type="button" data-home-location="${esc(system.id)}" ${system.deferred?'disabled':''}>${icon('pin')}<span>位置视图</span></button></div><div class="aux-home-location-children" id="${esc(locationId)}" ${locationOpen?'':'hidden'}>${shownLocations.map(location=>`<button type="button" data-dom-key="location:${esc(system.id)}:${esc(location.screenId)}" data-home-location="${esc(system.id)}" data-home-screen="${esc(location.screenId)}" title="${esc(location.label)}" ${system.deferred||location.disabled?'disabled':''}>${icon('layers')}<span>${esc(location.label)}</span></button>`).join('')}</div></div>`:'';
  return `<section class="aux-home-tree-group ${diagram?.systemId===system.id?'is-selected':''}" aria-label="${esc(system.label)}图纸"><div class="aux-home-tree-row"><button type="button" class="aux-home-tree-toggle" data-home-expand="${esc(system.id)}" aria-label="${open?'收起':'展开'}${esc(system.label)}" aria-expanded="${open}" aria-controls="aux-home-children-${esc(system.id)}">${icon('arrow')}</button><button type="button" class="aux-home-nav-item" ${system.deferred?'disabled':`data-view="${system.id}"`} title="${esc(system.description)}">${image(system)}<span>${esc(system.label)}</span><small>${system.deferred?'未接入':system.total}</small></button></div><div class="aux-home-tree-children" id="aux-home-children-${esc(system.id)}" ${open?'':'hidden'}>${children.map(kind=>`<button type="button" data-home-diagram="${kind.id}" data-home-system="${esc(system.id)}" ${diagram?.systemId===system.id&&diagram.kind===kind.id?'aria-current="page"':''}>${icon(kind.id==='architecture'?'devices':'layers')}<span>${kind.label}</span></button>`).join('')}${locationHTML}</div></section>`;
 }).join('')||'<p class="empty">没有匹配的子系统</p>'}</nav></aside>`;
}

export function renderHomeOverview({systems,layout,query,expandedId=null,locationExpandedId=null,locationsBySystem={},diagram=null,diagramHTML='',statusHTML,tabsHTML,stationHTML,stationToolsHTML='',alarmsHTML,lightingHTML,airHTML,esc,icon}){
 const systemImage=system=>`<img class="aux-home-system-icon" src="aux-asset:home-${system.image}.png" alt="" aria-hidden="true">`;
 return `<div class="aux-home-overview" data-dom-key="aux-home-overview">
  ${renderHomeNavigation({systems,query,expandedId,locationExpandedId,locationsBySystem,diagram,esc,icon})}
  <div class="aux-home-center"><div class="aux-home-view-switch">${tabsHTML}${!diagram&&layout==='station'?stationToolsHTML:''}</div>${diagramHTML|| (layout==='station'?`<div class="station-column center aux-home-station">${stationHTML}</div>`:`<section class="panel aux-home-systems" aria-labelledby="aux-home-systems-title"><div class="aux-home-panel-heading"><h2 id="aux-home-systems-title">分系统运行状态</h2></div><div class="aux-home-system-grid">${systems.map(system=>`<button type="button" class="aux-home-system-card is-${system.tone}" title="${esc(system.description)}" ${system.deferred?'disabled':`data-view="${system.id}"`}><span class="aux-home-system-main">${systemImage(system)}<span><strong>${esc(system.label)}</strong></span><span class="aux-home-system-status">${esc(system.status)}</span></span><span class="aux-home-system-footer">${system.deferred?'<span>功能待接入</span>':`<span><b>${system.total}</b><small>设备</small></span><span><b>${system.current}/${system.total}</b><small>采集可用</small></span><span><b>${system.abnormal===null?'—':system.abnormal}</b><small>异常${system.abnormal===null?'待同步':''}</small></span>`}<span class="aux-home-system-entry">${system.deferred?'':`进入 ${icon('arrow')}`}</span></span></button>`).join('')}</div></section>`)}</div>
  ${statusHTML}
  <aside class="aux-home-right" aria-label="告警与常用设备"><div class="v2-card-controls aux-home-controls">${lightingHTML}${airHTML}</div>${alarmsHTML}</aside>
 </div>`;
}
