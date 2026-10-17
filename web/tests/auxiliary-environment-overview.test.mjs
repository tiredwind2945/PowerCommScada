import test from 'node:test';
import assert from 'node:assert/strict';
import {createLocationContext,groupDevicesByLocation,environmentOverview} from '../features/auxiliary/environment-overview.mjs';
import {renderEnvironmentOverview} from '../features/auxiliary/environment-overview-render.mjs';
import {equipmentNamePresentation} from '../shared/point-recognition/presentation.mjs';
import {projectAuxiliarySnapshot} from '../features/auxiliary/projection.mjs';
const directory={projectId:'p',stations:[{stationId:'s',name:'站点',code:'S'}],areas:[
 {areaId:'f110',stationId:'s',parentAreaId:'',name:'110kV楼',type:'building'},
 {areaId:'f220',stationId:'s',parentAreaId:'',name:'220kV楼',type:'building'},
 {areaId:'r110',stationId:'s',parentAreaId:'f110',name:'控制室',type:'room'},
 {areaId:'r220',stationId:'s',parentAreaId:'f220',name:'控制室',type:'room'}],equipment:[]};
function device(id,name,areaId='',status='normal'){
 const raw={equipmentId:id,stationId:'s',areaId,name},naming=equipmentNamePresentation(raw);
 return {id,stationId:'s',name,displayName:naming.displayName,status,readings:[],locationContext:createLocationContext(directory)(raw,naming)};
}
test('directory identities own configured grouping, and name hints never create or merge rooms',()=>{
 const a=device('a','空调#35kV室','r110'),b=device('b','空调#35kV室','r220'),c=device('c','空调#220kV主控室'),d=device('d','SF6_110kVGIS室#SF6监测1'),u=device('u','未知终端');
 const devices=[a,b,c,d,u],before=structuredClone({directory,devices});
 assert.equal(a.locationContext.source,'directory');assert.equal(a.locationContext.path,'110kV楼 / 控制室');
 assert.notEqual(a.locationContext.key,b.locationContext.key);assert.equal(c.locationContext.source,'name');assert.equal(d.locationContext.label,'110kVGIS室');assert.equal(u.locationContext.source,'unknown');
 const groups=groupDevicesByLocation(devices);assert.equal(groups.length,5);assert.equal(groups.reduce((n,g)=>n+g.devices.length,0),5);
 assert.equal(groups.find(g=>g.devices.includes(a)).displayLabel,'110kV楼 / 控制室');
 assert.deepEqual({directory,devices},before);
});
const typed=(id,kind,status='normal')=>({...device(id,kind,'r110',status),card:{type:{id:'generic',visual:{id:kind,label:kind}}}});
test('type summary includes every device including late faults and unknown quality',()=>{
 const devices=Array.from({length:42},(_,i)=>typed('sf6-'+i,'sf6'));
 devices.push(typed('air','air'),typed('sensor','sensor'),typed('water','water'),typed('fan','fan'),typed('weather','weather'));
 devices[40].status='danger';devices[41].status='offline';devices.find(d=>d.id==='water').activeAlarm=true;
 const before=structuredClone(devices),model=environmentOverview(devices);
 assert.equal(model.total,47);assert.equal(model.validCount,46);assert.equal(model.unknownCount,1);assert.equal(model.abnormalCount,2);
 assert.deepEqual(model.types.map(t=>t.id),['air','sensor','sf6','water','fan','weather']);
 assert.equal(model.types.find(t=>t.id==='sf6').total,42);assert.equal(model.types.find(t=>t.id==='sf6').validCount,41);assert.equal(model.types.find(t=>t.id==='sf6').unknownCount,1);
 assert.equal(model.types.reduce((n,t)=>n+t.total,0),47);assert.deepEqual(devices,before);
});
test('unknown and unconfigured device types remain visible without inventing missing types',()=>{
 const devices=[typed('air','air'),typed('u','custom<type>','offline')];
 const model=environmentOverview(devices);assert.deepEqual(model.types.map(t=>t.id),['air','custom<type>']);assert.equal(model.types[1].icon,'devices');assert.equal(model.types[1].unknownCount,1);
 assert.deepEqual(environmentOverview(devices.slice(1)).types.map(t=>t.id),['custom<type>']);assert.equal(environmentOverview([]).total,0);
});
test('selected design renders type totals and full-list entries instead of four representatives',()=>{
 const html=renderEnvironmentOverview(environmentOverview([typed('a','air'),typed('s','sf6','offline')]),()=>'<img alt="">');
 assert.match(html,/data-open-environment-type="air"/);assert.match(html,/data-open-environment-type="sf6"/);assert.match(html,/data-open-environment-type="all"/);assert.match(html,/查看全部2台设备/);assert.match(html,/有效 <b>0<\/b> · 未知 <b>1<\/b>/);
 assert.doesNotMatch(html,/environment-group-cards|data-device=|评审示意|状态为示意/);
});
test('unavailable alarm state never becomes a false zero and known abnormal values still count as valid data',()=>{
 const devices=[typed('bad','air','danger')],model=environmentOverview(devices,{alarmReady:false});
 assert.equal(model.validCount,1);assert.equal(model.abnormalCount,null);assert.equal(model.types[0].abnormalCount,null);
 const html=renderEnvironmentOverview(model,()=>'<img alt="">');assert.match(html,/告警状态待同步/);assert.match(html,/data-summary-abnormal>—/);
});
test('summary escapes unknown type labels and represents empty configuration explicitly',()=>{
 const html=renderEnvironmentOverview(environmentOverview([typed('u','custom<type>','offline')]),()=>'<img alt="">');
 assert.match(html,/custom&lt;type&gt;/);assert.doesNotMatch(html,/<type>/);assert.match(renderEnvironmentOverview(environmentOverview([]),()=>''),/尚未配置环境设备/);
});
test('published projection carries location evidence without changing source names, areas, bindings or point sets',()=>{
 const raw={equipmentId:'e',stationId:'s',areaId:'',category:'environment',name:'空调',code:'E',slots:[{slotId:'slot',name:'空调#220kV主控室通信状态',unit:'',allowedPointTypes:['single_point']}],pointBindings:[{slotId:'slot',pointId:'p1'}],attributeDefinitions:[],attributeValues:[]};
 const input={directory:{...directory,equipment:[raw]},revisionId:'r',points:[],readings:{},alarms:[],preview:true},before=structuredClone(input),snapshot=projectAuxiliarySnapshot(input),d=snapshot.devices[0];
 assert.equal(d.name,'空调');assert.equal(d.locationContext.source,'name');assert.equal(d.locationContext.label,'220kV主控室');assert.equal(d.card.type.locationContext,d.locationContext);assert.deepEqual(d.card.pointIds,['p1']);assert.equal(d.status,'offline');assert.deepEqual(input,before);
});
