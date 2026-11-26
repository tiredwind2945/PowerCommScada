import test from 'node:test';
import assert from 'node:assert/strict';
import {homeSystems,renderHomeOverview,renderHomeNavigation,homeSystemDefinitions} from '../features/auxiliary/v2/home-overview.mjs';
import {renderHomeDiagram,validHomeDiagram,homeDiagramKinds} from '../features/auxiliary/v2/home-diagrams.mjs';
const known={alarmReady:true,alarmUncertain:false,preview:false};
const device=(id,module,extra={})=>({id,module,status:'normal',readings:[{current:true}],card:{type:{id:'generic'},sample:{unknown:false}},...extra});
test('homepage groups preserve every authorized device in existing sections',()=>{
 const devices=[device('a','security'),device('b','environment'),device('c','lighting'),device('d','water'),device('e','power'),device('f','general'),device('g','fire'),device('h','monitoring'),device('i','water',{type:'level'})];
 const groups=homeSystems(devices,known,[...new Set(devices.map(item=>item.module))]);
 assert.equal(groups.length,8);
 assert.equal(groups.find(group=>group.id==='monitoring').total,3);
 assert.equal(groups.reduce((total,group)=>total+group.total,0),devices.length);
 assert.equal(groups.find(group=>group.id==='water').total,2);
 assert.equal(groups.find(group=>group.id==='environment').total,1);
 for(const deferred of groups.filter(group=>group.deferred)){assert.equal(deferred.total,0);assert.equal(deferred.status,'尚未接入');}
 assert.equal(homeSystems(devices,known,['security']).reduce((n,g)=>n+g.total,0),1);
});
test('unknown data and pending alarm scope never become healthy zeroes',()=>{
 const devices=[device('unknown','lighting',{status:'offline',readings:[{current:false}]}),device('alarm','security',{activeAlarm:true})];
 const groups=homeSystems(devices,known,['lighting','security']);
 assert.match(groups.find(group=>group.id==='lighting').status,/数据未知/);
 assert.equal(groups.find(group=>group.id==='security').abnormal,1);
 for(const snapshot of [{...known,alarmReady:false},{...known,alarmUncertain:true},{...known,preview:true}]){
  const group=homeSystems(devices,snapshot,['lighting','security']).find(group=>group.id==='security');
  assert.equal(group.abnormal,null);assert.equal(group.status,'告警待同步');
 }
 const empty=homeSystems([],known,[]);assert.ok(empty.filter(group=>!group.deferred).every(group=>group.status==='尚未配置'));
});
test('homepage search and deferred entry markup remain scoped and escaped',()=>{
 const esc=value=>String(value).replaceAll('&','&amp;').replaceAll('<','&lt;').replaceAll('"','&quot;');
 const html=renderHomeOverview({systems:homeSystems([],known,[]),layout:'cards',query:'<环境',statusHTML:'',tabsHTML:'',stationHTML:'',alarmsHTML:'',lightingHTML:'',airHTML:'',esc,icon:()=>''});
 assert.match(html,/value="&lt;环境"/);assert.match(html,/没有匹配的子系统/);
 assert.equal((html.match(/class="aux-home-system-card/g)||[]).length,8);
 assert.doesNotMatch(html,/data-view="inspection"|data-view="emergency"|南河|模拟数据/);
});
const escape=value=>String(value).replaceAll('&','&amp;').replaceAll('<','&lt;').replaceAll('"','&quot;');
test('all subsystem reference diagrams remain read-only and reject unknown identifiers',()=>{
 for(const system of homeSystemDefinitions)for(const kind of homeDiagramKinds){
  const reference={systemId:system.id,kind:kind.id};assert.ok(validHomeDiagram(reference));
  const html=renderHomeDiagram(reference,{systemLabel:'<测试站>',esc:escape});
  assert.match(html,/参考示意/);assert.match(html,/&lt;测试站>/);assert.match(html,/<svg/);
  assert.doesNotMatch(html,/data-device-control|data-equipment-run|data-view=|data-action=|模拟读数|南河/);
 }
 for(const reference of [null,{}, {systemId:'__proto__',kind:'architecture'},{systemId:'security',kind:'unknown'}]){
  assert.equal(validHomeDiagram(reference),false);assert.equal(renderHomeDiagram(reference,{systemLabel:'站点',esc:escape}),'');
 }
});
test('diagram search exposes matching children without enabling deferred operations',()=>{
 const html=renderHomeNavigation({systems:homeSystems([],known,[]),query:'原理图',expandedId:null,esc:escape,icon:()=>''});
 assert.equal((html.match(/data-home-diagram="schematic"/g)||[]).length,8);
 assert.doesNotMatch(html,/data-home-diagram="architecture"|data-view="inspection"|data-view="emergency"/);
 assert.equal((html.match(/aria-expanded="true"/g)||[]).length,1);
 const collapsed=renderHomeNavigation({systems:homeSystems([],known,[]),query:'原理图',expandedId:'',esc:escape,icon:()=>''});
 assert.doesNotMatch(collapsed,/aria-expanded="true"/);
});
test('diagram selection has one current item and does not create a second full-station selection',()=>{
 const html=renderHomeNavigation({systems:homeSystems([],known,[]),query:'',expandedId:'environment',diagram:{systemId:'environment',kind:'architecture'},esc:escape,icon:()=>''});
 assert.equal((html.match(/aria-current="page"/g)||[]).length,1);
 assert.match(html,/data-home-diagram="architecture" data-home-system="environment" aria-current="page"/);
 assert.match(html,/aria-label="收起环境监控" aria-expanded="true"/);
});
