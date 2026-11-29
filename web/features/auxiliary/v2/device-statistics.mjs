import {deviceLocationContext} from '../environment-overview.mjs';

const collator=new Intl.Collator('zh-CN',{numeric:true});
const groupPageSize=6;
const statuses=[
 {id:'normal',label:'正常'},
 {id:'danger',label:'告警 / 故障'},
 {id:'warning',label:'异常'},
 {id:'offline',label:'数据未知'},
];
const emptyCounts=()=>({normal:0,danger:0,warning:0,offline:0});

function statusOf(device){
 if(device.status==='offline')return 'offline';
 if(device.status==='danger'||device.activeAlarm)return 'danger';
 return device.status==='warning'||device.status==='normal'?device.status:'offline';
}

function groupFor(device,dimension){
 if(dimension==='location'){
  const {key,path,label,source}=deviceLocationContext(device);
  return {key,label:source==='name'?`${label}（待核对）`:path||label};
 }
 const type=device.card?.type;
 return {key:device.specialized?.profileId||type?.id||'generic',label:device.specialized?.label||type?.name||'通用设备'};
}

function groupDevices(devices,dimension,counts){
 const groups=new Map();
 for(const device of devices){
  const {key,label}=groupFor(device,dimension);
  let group=groups.get(key);
  if(!group){
   group={key,label,total:0,...emptyCounts()};
   groups.set(key,group);
  }
  const status=statusOf(device);
  group.total++;
  group[status]++;
  counts[status]++;
 }
 return [...groups.values()].sort((a,b)=>b.total-a.total||collator.compare(a.label,b.label)||collator.compare(a.key,b.key));
}

export function renderDeviceStatistics({configuredCount,devices,pageDevices,allStates,view,escape}){
 const counts=emptyCounts(),groups=groupDevices(devices,view.dimension,counts);
 const statusCounts=allStates?counts:emptyCounts();
 if(!allStates)for(const device of pageDevices)statusCounts[statusOf(device)]++;
 const statusTotal=allStates?devices.length:pageDevices.length;
 const pages=Math.max(1,Math.ceil(groups.length/groupPageSize));
 view.page=Math.min(view.page,pages-1);
 const rows=groups.slice(view.page*groupPageSize,(view.page+1)*groupPageSize);
 const columns=[
  {id:'total',label:'台数'},
  ...(allStates?[{id:'danger',label:'告警/故障'},{id:'warning',label:'异常'},{id:'offline',label:'未知'}]:[]),
 ];
 const dimensionLabel=view.dimension==='type'?'类型':'位置';
 return `<aside class="panel aux-device-stats" aria-labelledby="aux-device-stats-title">
  <div class="panel-head"><h2 id="aux-device-stats-title">设备统计</h2></div>
  <div class="aux-device-stats-body">
   <dl class="aux-device-stats-totals">
    <div><dt>模块设备</dt><dd><strong>${configuredCount}</strong> 台</dd></div>
    <div><dt>当前筛选</dt><dd><strong>${devices.length}</strong> 台</dd></div>
   </dl>
   <section class="aux-device-stats-status" aria-label="${allStates?'设备状态':'本页设备状态'}">
    <h3>${allStates?'设备状态':'本页设备状态'}</h3>
    ${statusTotal?`<div class="aux-device-stats-bar" aria-hidden="true">${statuses.filter(({id})=>statusCounts[id])
     .map(({id})=>`<span data-tone="${id}" style="flex-grow:${statusCounts[id]}"></span>`).join('')}</div>`:''}
    <dl class="aux-device-stats-counts">${statuses.map(({id,label})=>`<div data-dom-key="stat:${id}">
     <dt><span class="aux-device-stats-dot" data-tone="${id}" aria-hidden="true"></span>${label}</dt>
     <dd><strong>${statusCounts[id]}</strong><small>${statusTotal?Math.round(statusCounts[id]*100/statusTotal)+'%':'—'}</small></dd>
    </div>`).join('')}</dl>
   </section>
   <section class="aux-device-stats-breakdown" aria-label="设备分布">
    <div class="aux-device-stats-group-head">
     <div class="tabs" role="group" aria-label="设备分组维度">${[['type','按类型'],['location','按位置']].map(([id,label])=>
      `<button type="button" data-dom-key="stat-dimension:${id}" data-statistics-dimension="${id}" aria-pressed="${view.dimension===id}" class="${view.dimension===id?'active':''}">${label}</button>`).join('')}</div>
     <span>${groups.length} ${view.dimension==='type'?'类':'处'}</span>
    </div>
    ${rows.length?`<table class="aux-device-stats-groups" aria-label="按${dimensionLabel}统计">
     <thead><tr><th scope="col">${dimensionLabel}</th>${columns.map(({label})=>`<th scope="col">${label}</th>`).join('')}</tr></thead>
     <tbody>${rows.map(group=>`<tr data-dom-key="stat-group:${escape(group.key)}"><th scope="row">${escape(group.label)}</th>
      ${columns.map(({id})=>`<td data-tone="${group[id]?id:''}">${group[id]}</td>`).join('')}</tr>`).join('')}</tbody>
    </table>`:'<div class="aux-device-stats-empty">暂无符合条件的设备</div>'}
    ${pages>1?`<nav class="aux-device-stats-pager" aria-label="统计分组分页">
     <button type="button" class="button" data-statistics-page="previous" ${view.page?'':'disabled'}>上一组</button>
     <span>${view.page+1} / ${pages}</span>
     <button type="button" class="button" data-statistics-page="next" ${view.page+1<pages?'':'disabled'}>下一组</button>
    </nav>`:''}
   </section>
  </div>
 </aside>`;
}
