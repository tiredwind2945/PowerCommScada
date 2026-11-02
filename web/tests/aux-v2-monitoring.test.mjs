import test from 'node:test';
import assert from 'node:assert/strict';
import {DEVICES} from '../dev/prototypes/aux-control-review-v2/demo-data.mjs';
import {monitoringItem,monitoringOverview,monitoringHistory} from '../dev/prototypes/aux-control-review-v2/monitoring-presentation.mjs';
import {renderMonitoringDetail,renderMonitoringItems} from '../dev/prototypes/aux-control-review-v2/monitoring-view.mjs';
import {dataQuality} from '../dev/prototypes/aux-control-review-v2/measurement-presentation.mjs';

const fresh=id=>structuredClone(DEVICES.find(device=>device.id===id));
const esc=value=>String(value).replace(/[&<>"']/g,char=>({'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;',"'":'&#39;'}[char]));
const api={esc,icon:()=>''};
const detail=item=>renderMonitoringDetail({...item,device:{...item.device,pointSlots:[]}},api);

test('monitored objects and collection locations remain distinct without modifying inputs',()=>{
 const device=fresh('oil1'),before=structuredClone(device),item=monitoringItem(device);
 assert.equal(item.object,'1# 主变');assert.equal(item.collectionLocation,'1F / 控制室');
 assert.equal(item.insight.label,'距上限 38.2℃');assert.equal(item.insight.trend,'近1h ↑1.2℃');
 assert.equal(item.history.validCount,2);assert.deepEqual(device,before);
 assert.match(detail(item),/查看监测对象/);assert.match(detail(item),/查看采集位置/);
});

test('missing, blank, invalid and boolean readings never become zero or valid observations',()=>{
 for(const value of [null,undefined,'','  ',false,[],{},'bad']){
  const item=monitoringItem({...fresh('oil1'),value});assert.equal(item.known,false);assert.equal(item.reading,'—');assert.equal(item.value,null);
 }
 const zero=monitoringItem({...fresh('oil1'),value:0});assert.equal(zero.known,true);assert.equal(zero.reading,'0');
});

test('current data loss hides the value and comparison while preserving explicitly historical samples',()=>{
 const item=monitoringItem(fresh('pd1'),{statusOf:()=> 'offline',qualityOf:device=>dataQuality(device,true)});
 assert.equal(item.known,false);assert.equal(item.unit,'');assert.equal(item.insight.available,false);assert.equal(item.history.validCount,2);
 const html=detail(item);assert.match(html,/历史样本，不能代表当前状态/);assert.match(html,/当前量测待同步/);assert.match(html,/12.6pC/);
});

test('active acknowledgements retain severity, recovered pending records remain separate, and unknown quality coexists',()=>{
 const device=fresh('oil1');
 const alarms=[{id:'active',device:device.id,state:'active',ack:true,severity:'danger',title:'过温'}, {id:'recovered',device:device.id,state:'recovered',ack:false,severity:'warning',title:'历史越限'}];
 const model=monitoringOverview([device],{alarms,statusOf:()=> 'offline',qualityOf:d=>dataQuality(d,true)});
 assert.equal(model.abnormal,1);assert.equal(model.unknown,1);assert.equal(model.items[0].active.length,1);assert.equal(model.items[0].records.length,2);
 assert.match(detail(model.items[0]),/1条发生中 · 1条待确认/);
});

test('homepage cap does not lose site-wide counts or hide a later alarm behind normal favorites',()=>{
 const normal=Array.from({length:10},(_,index)=>({...fresh('oil1'),id:'normal-'+index,name:'量测'+index}));
 const bad={...fresh('pd1'),id:'abnormal',status:'danger'},unknown={...fresh('sf6'),id:'unknown',quality:'bad'};
 const model=monitoringOverview([...normal,unknown,bad]);
 assert.equal(model.total,12);assert.equal(model.items.length,4);assert.equal(model.hidden,8);assert.equal(model.abnormal,1);assert.equal(model.unknown,1);
 assert.deepEqual(model.items.slice(0,2).map(item=>item.device.id),['abnormal','unknown']);
});

test('bad samples break chart segments and untrusted times are never assigned receive timestamps',()=>{
 const device=fresh('oil1');device.history.splice(1,0,{time:'2026-10-14T09:12:16+08:00',value:100,quality:'bad'});
 const history=monitoringHistory(device);assert.equal(history.validCount,2);assert.deepEqual(history.segments.map(segment=>segment.length),[1,1]);
 assert.doesNotMatch(detail(monitoringItem(device)),/<polyline/);
 device.sourceTime=null;const item=monitoringItem(device);assert.equal(item.sourceTime,'时标待同步');assert.equal(item.receivedTime,'2026-10-14 09:42:18');
 assert.equal(item.insight.trend,'');
});

test('UPS shows the actual mode without inventing battery, load, endurance or numeric history',()=>{
 const item=monitoringItem(fresh('ups1'),{signalOf:()=> '电池供电',statusOf:()=> 'warning'});
 assert.equal(item.reading,'电池供电');assert.equal(item.hint,'续航数据未接入');assert.equal(item.value,null);assert.equal(item.history.samples.length,0);
 const html=detail(item);assert.match(html,/电池电量、负载与预计续航未接入/);assert.doesNotMatch(html,/42 分钟|49.3|<svg/);
});

test('an observed exceedance is a comparison, not a fabricated alarm or mutated device state',()=>{
 const device={...fresh('oil1'),value:'90'},item=monitoringItem(device);
 assert.equal(item.insight.label,'超上限 5℃');assert.equal(item.severity,null);assert.equal(item.records.length,0);assert.equal(device.status,'normal');
 const html=renderMonitoringItems(monitoringOverview([device]),api);assert.match(html,/超上限 5℃/);assert.doesNotMatch(html,/<progress/);
});
