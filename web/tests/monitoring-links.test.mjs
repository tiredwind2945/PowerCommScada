import test from 'node:test';
import assert from 'node:assert/strict';
import {createMonitoringLinkIndex,monitoringLinkContext,monitoringLinkPage,monitoringLinkPointIds} from '../features/auxiliary/monitoring-links.mjs';
const resource=(id,profile='camera',stationId='s')=>({id,name:'同名视频源',stationId,module:profile==='camera'?'security':'monitoring',specialized:{profileId:profile,relatedIds:[],roles:[{id:'online',slotId:'online',configured:true,pointId:id+'-point',current:true,active:false,value:'离线'}]},readings:[{pointId:id+'-point'},{pointId:id+'-unused'}]});
const source=(id,relatedIds,stationId='s')=>({id,name:'同名业务设备',stationId,module:'fire',specialized:{profileId:'fireController',relatedIds,roles:[{id:'fire',slotId:'fire',configured:true,pointId:id+'-point'}]}});
function fixture(){const devices=[source('source',['cam0','cam1','cam2','cam3','patrol']),source('another',['cam0']),...Array.from({length:4},(_,i)=>resource('cam'+i)),resource('patrol','patrol'),source('other-station',['cam0'],'other')];return {devices,index:createMonitoringLinkIndex(devices)};}
const context=(index,id='source',extra={})=>monitoringLinkContext(index,id,{stationId:'s',...extra});

test('explicit outgoing relations preserve stable IDs and directory order for same names',()=>{
 const {index}=fixture(),model=context(index);assert.equal(model.items.length,5);assert.deepEqual(model.items.map(item=>item.id),['cam0','cam1','cam2','cam3','patrol']);assert.ok(model.items.every(item=>item.device));assert.equal(model.incoming,false);
});
test('media reverse lookup uses same-station references and stable source ordering',()=>{
 const {index}=fixture(),model=context(index,'cam0');assert.equal(model.incoming,true);assert.deepEqual(model.items.map(item=>item.id),['another','source']);
 assert.deepEqual(context(index,'cam2').items.map(item=>item.id),['source']);
});
test('cross-station, missing and wrong-type references are explicit and unreadable',()=>{
 const devices=[source('source',['cross','missing','ordinary']),resource('cross','camera','other'),source('ordinary',[])],model=context(createMonitoringLinkIndex(devices));
 assert.deepEqual(model.items.map(item=>item.reason),['关联跨站','关联设备不在当前目录','关联目标不是视频／巡视设备']);assert.deepEqual(monitoringLinkPointIds(model,0,{open:true}),[]);
});
test('disabled target and source modules cannot expand read scopes',()=>{
 const {index}=fixture(),model=context(index,'source',{enabledModules:['fire','monitoring']});assert.equal(model.items[0].reason,'所属模块未启用');assert.deepEqual(monitoringLinkPointIds(model,1,{open:true}),['patrol-point']);
 assert.deepEqual(context(index,'source',{enabledModules:['security']}).items,[]);
});
test('names, external platform IDs and installation areas never imply a relation',()=>{
 const {devices}=fixture();devices[0].specialized.relatedIds=[];devices[0].name='cam0';devices[0].specialized.externalObjectId='cam0';devices[0].room='cam0';const model=context(createMonitoringLinkIndex(devices));assert.equal(model.items.length,0);
});
test('four-item paging bounds both directions, clamps invalid pages and preserves full count',()=>{
 const {devices,index}=fixture(),model=context(index);assert.equal(monitoringLinkPage(model).items.length,4);assert.deepEqual(monitoringLinkPage(model,1).items.map(item=>item.id),['patrol']);assert.equal(monitoringLinkPage(model,100).number,1);assert.equal(monitoringLinkPage(model,-1).number,0);assert.equal(monitoringLinkPage(model,NaN).total,5);
 for(let i=0;i<10;i++)devices.push(source('reverse'+i,['cam0']));const reverse=context(createMonitoringLinkIndex(devices),'cam0');assert.equal(reverse.items.length,12);assert.equal(monitoringLinkPage(reverse,2).items.length,4);
});
test('closed/preview context adds no subscriptions; open scope only includes visible explicit roles',()=>{
 const {index}=fixture(),model=context(index);assert.deepEqual(monitoringLinkPointIds(model),[]);assert.deepEqual(monitoringLinkPointIds(model,0,{open:true,preview:true}),[]);
 assert.deepEqual(monitoringLinkPointIds(model,0,{open:true}),['cam0-point','cam1-point','cam2-point','cam3-point']);assert.deepEqual(monitoringLinkPointIds(model,1,{open:true}),['patrol-point']);assert.ok(!monitoringLinkPointIds(model,0,{open:true}).includes('cam0-unused'));
});
test('values, quality and display-name changes cannot alter their own subscription key',()=>{
 const {devices,index}=fixture(),before=context(index);const changed=structuredClone(devices);for(const device of changed){device.name='改名';for(const role of device.specialized.roles){role.current=false;role.active=null;role.value='—';role.quality='陈旧';}}
 const after=context(createMonitoringLinkIndex(changed));assert.equal(before.key,after.key);assert.deepEqual(monitoringLinkPointIds(before,0,{open:true}),monitoringLinkPointIds(after,0,{open:true}));
});
test('relation/role binding/target type/module changes invalidate the metadata key',()=>{
 const {devices,index}=fixture(),before=context(index);
 for(const change of [d=>d[0].specialized.relatedIds.pop(),d=>d[2].specialized.roles[0].pointId='replacement',d=>d[2].specialized.roles[0].slotId='replacement',d=>d[2].specialized.profileId='patrol']){
  const next=structuredClone(devices);change(next);assert.notEqual(context(createMonitoringLinkIndex(next)).key,before.key);
 }
 assert.notEqual(context(index,'source',{enabledModules:['fire','monitoring']}).key,before.key);
});
test('shared logical points deduplicate without reading unconfigured roles',()=>{
 const {devices}=fixture();devices[2].specialized.roles[0].pointId='shared';devices[3].specialized.roles[0].pointId='shared';devices[2].specialized.roles.push({id:'fault',configured:false,pointId:'not-configured'});
 const ids=monitoringLinkPointIds(context(createMonitoringLinkIndex(devices)),0,{open:true});assert.equal(ids.filter(id=>id==='shared').length,1);assert.ok(!ids.includes('not-configured'));
});
test('missing source or requested wrong station fails closed',()=>{
 const {index}=fixture();assert.deepEqual(context(index,'missing').items,[]);assert.deepEqual(monitoringLinkContext(index,'source',{stationId:'other'}).items,[]);
});
test('legacy projected related metadata stays compatible while explicit missing IDs are retained',()=>{
 const {devices}=fixture();delete devices[0].specialized.relatedIds;devices[0].specialized.related=[{id:'cam0',name:'目录显示名'}];let model=context(createMonitoringLinkIndex(devices));assert.deepEqual(model.items.map(item=>item.id),['cam0']);
 devices[0].specialized.relatedIds=['missing'];model=context(createMonitoringLinkIndex(devices));assert.equal(model.items[0].reason,'关联设备不在当前目录');
});
