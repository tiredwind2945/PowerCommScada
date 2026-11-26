import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import {floorBackgroundKey,floorElementsFromSvg} from '../features/auxiliary/floor-geometry.mjs';
import {locationDevicePresentation,locationMarkers} from '../features/auxiliary/location-presentation.mjs';
import {locationPointIds} from '../features/auxiliary/location-model.mjs';

test('source artwork requires the complete persisted background, independent of object key order or element IDs',()=>{
 const svg=fs.readFileSync(new URL('../features/auxiliary/assets/station-floor-1.svg',import.meta.url),'utf8');
 const scene={width:960,height:560,background:'#ffffff',elements:floorElementsFromSvg(svg),resources:[]};
 const key=floorBackgroundKey(scene);
 const reordered={...scene,elements:scene.elements.map(element=>Object.fromEntries(Object.entries({...element,id:'different'}).reverse()))};
 assert.equal(floorBackgroundKey(reordered),key);
 assert.equal(floorBackgroundKey({...scene,elements:[...scene.elements,{equipmentId:'actual-equipment',x:10,y:20}]}),key);
 for(const change of [s=>{s.elements[3].points[0].x+=1;},s=>{s.elements[0].binding={pointId:'live'};},s=>{s.background='#eeeeee';},s=>{s.resources.push({id:'other'});},s=>{s.cadBackground={stationId:'s'};}]){
  const changed=structuredClone(scene);change(changed);assert.notEqual(floorBackgroundKey(changed),key);
 }
});
test('map markers use persisted geometry and stable equipment associations, with separate repeated placements',()=>{
 const scene={elements:[
  {equipmentId:'actual',groupId:'g',kind:'text',x:200,y:120,width:100,height:20},
  {equipmentId:'actual',groupId:'g',kind:'ellipse',x:90,y:70,width:20,height:20},
  {equipmentId:'actual',groupId:'second',kind:'image',x:400,y:200,width:40,height:40},
  {equipmentId:'foreign',kind:'ellipse',x:100,y:200,width:20,height:20}
 ]};
 const before=structuredClone(scene),markers=locationMarkers(scene,[{equipmentId:'actual'}]);
 assert.deepEqual(markers.map(m=>[m.equipmentId,m.x,m.y]),[['actual',100,80],['actual',420,220]]);
 assert.deepEqual(scene,before);
});
test('status icons and readable values use the existing typed card roles; unknown values never look healthy',()=>{
 const device={name:'控制室烟感 S01',code:'configuration:code',room:'站 / 1层 · 控制室',sourceTime:'2026-10-16 08:00:01 UTC',readings:[],card:{type:{id:'smoke',roles:[{id:'alarm',name:'烟雾报警',bound:true,current:true,type:'singlePoint',on:'烟雾报警',off:'未报警'}]},sample:{tone:'normal',unknown:false,status:'数据有效',values:{alarm:false}}}};
 const normal=locationDevicePresentation(device);
 assert.equal(normal.code,'S01');assert.equal(normal.icon,'fire');assert.equal(normal.summary,'未报警');assert.equal(normal.tone,'normal');assert.deepEqual(normal.readings,[]);
 const renamed=locationDevicePresentation({...device,name:'风机名字不会改类型'});assert.equal(renamed.icon,'fire');assert.equal(renamed.summary,'未报警');
 const unknown=locationDevicePresentation({...device,card:{...device.card,sample:{...device.card.sample,unknown:true,tone:'unknown'}}});assert.equal(unknown.summary,'—');assert.equal(unknown.tone,'offline');
 const generic={...device,readings:[{label:'计数',current:true,value:'18446744073709551615',unit:''}],card:{type:{id:'generic',roles:[]},sample:device.card.sample}};
 assert.equal(locationDevicePresentation(generic).summary,'18446744073709551615');
});
test('the visible map collects every actual device binding for separately budgeted subscriptions',()=>{
 const scene={elements:[{equipmentId:'a',binding:{pointId:'primary'}}]};
 const devices=[{equipmentId:'foreign',pointBindings:[{pointId:'hidden'}]},{equipmentId:'a',pointBindings:[{pointId:'primary'},{pointId:'fault'},{pointId:'humidity'}]}];
 assert.deepEqual(locationPointIds(scene,devices),['primary','fault','humidity']);
 assert.equal(locationPointIds(scene,[{equipmentId:'a',pointBindings:Array.from({length:40},(_,i)=>({pointId:'p'+i}))}]).length,41);
});
test('imported generic measurements use the same readable values in location summaries; long generated codes remain display-only',()=>{
 const device={id:'equipment-'+ 'a'.repeat(40),name:'温湿度',code:'equipment-'+ 'a'.repeat(40),room:'站 / 房间',sourceTime:'2026-10-17 00:00:00 UTC',readings:[],card:{type:{id:'generic',roles:[{id:'primary',name:'温度',type:'analog',bound:true,current:true,unit:''}]},sample:{unknown:false,tone:'normal',status:'数据有效',values:{primary:23.123456789}}}};
 const before=structuredClone(device),shown=locationDevicePresentation(device);assert.equal(shown.code,'ID AAAAAA');assert.equal(shown.summary,'23.12');assert.equal(shown.fields[0].label,'温度');assert.deepEqual(device,before);
});

test('unknown device status masks generic fallback readings even when a row still carries its last valid value',()=>{
 const device={name:'设备',code:'S01',room:'控制室',sourceTime:'—',readings:[{label:'温度',current:true,value:'23.6',unit:'℃'}],card:{type:{id:'generic',roles:[]},sample:{unknown:true,tone:'unknown',status:'数据未知',values:{}}}};
 const view=locationDevicePresentation(device);assert.equal(view.fields[0].value,'—');assert.equal(view.tone,'offline');assert.equal(view.status,'数据未知');
});
